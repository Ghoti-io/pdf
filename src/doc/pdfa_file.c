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

/*
 * PDF/A-2 6.1: how the file is written.  The objects written at an offset are
 * read again as bytes, since what the parser forgives is what these rules ask
 * about.  Objects inside object streams have no header to get wrong.
 */

#include "pdfa_internal.h"
#include <ghoti.io/pdf/object.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  GPDF_Doc * doc;
  GPDF_CheckReport * report;
  GPDF_Result result;
  GPDF_Ref at;
  size_t page;
  bool content; /* The bytes are a content stream's. */
} File;

static void found(File * f, const char * clause, int test) {
  if (!gpdf_pdfa_found(f->report, clause, test, f->at, f->page)) {
    f->result = GPDF_ERR_OOM;
  }
}

/* A finding under the part's own numbers. */
static void own_found(File * f, const char * clause, int test) {
  if (!gpdf_pdfa_own(f->report, clause, test, f->at, f->page)) {
    f->result = GPDF_ERR_OOM;
  }
}

static int part_of(const File * f) {
  return gpdf_pdfa_part(gpdf_check_report_level(f->report));
}

/* How long a string may be. */
static size_t longest(const File * f) {
  return part_of(f) == 1 ? 65535 : 32767;
}

static bool is_space(uint8_t c) {
  return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32;
}

static bool is_eol(uint8_t c) {
  return c == 10 || c == 13;
}

static bool is_delimiter(uint8_t c) {
  return c && strchr("()<>[]{}/%", c);
}

static bool is_regular(uint8_t c) {
  return !is_space(c) && !is_delimiter(c);
}

static int hex(uint8_t c) {
  return c >= '0' && c <= '9' ? c - '0'
      : c >= 'A' && c <= 'F'  ? c - 'A' + 10
      : c >= 'a' && c <= 'f'  ? c - 'a' + 10
                              : -1;
}

static bool word_at(
    const uint8_t * p, size_t n, size_t at, const char * word) {
  const size_t length = strlen(word);
  return at + length <= n && !memcmp(p + at, word, length);
}

static size_t digits(const uint8_t * p, size_t n, size_t at) {
  size_t i = at;
  while (i < n && p[i] >= '0' && p[i] <= '9') {
    i++;
  }
  return i - at;
}

static void header(File * f) {
  gpdf_View view;
  if (gpdf_source_view(f->doc->source, f->doc->allocator, 0, 1100, &view) !=
      GPDF_OK) {
    f->result = GPDF_ERR_IO;
    return;
  }
  const uint8_t * p = view.data;
  size_t n = view.length;
  const bool four = part_of(f) == 4;
  /* Part 1 asks for a version number and no more. */
  const bool numbered = part_of(f) == 1
      ? n > 7 && !memcmp(p, "%PDF-", 5) && digits(p, n, 5) && p[6] == '.' &&
          digits(p, n, 7)
      : n > 8 && !memcmp(p, four ? "%PDF-2." : "%PDF-1.", 7) && p[7] >= '0' &&
          p[7] <= (four ? '9' : '7') && is_eol(p[8]);
  if (!numbered) {
    found(f, "6.1.2", 1);
  }
  /* The comment is asked for after the header, wherever that is. */
  size_t at = 0;
  while (at + 5 < n && memcmp(p + at, "%PDF-", 5)) {
    at++;
  }
  while (at < n && !is_eol(p[at])) {
    at++;
  }
  at += at < n && p[at] == 13 && at + 1 < n && p[at + 1] == 10 ? 2 : 1;
  if (!(at + 5 <= n && p[at] == '%' && p[at + 1] > 127 && p[at + 2] > 127 &&
          p[at + 3] > 127 && p[at + 4] > 127)) {
    found(f, "6.1.2", 2);
  }
  gpdf_view_release(&view, f->doc->allocator);
}

/* One end of line at `at`: how long, or 0. */
static size_t eol(const uint8_t * p, size_t n, size_t at) {
  if (at < n && p[at] == 13) {
    return at + 1 < n && p[at + 1] == 10 ? 2 : 1;
  }
  return at < n && p[at] == 10;
}

/* The cross-reference tables: the line of `xref` and of each subsection. */
static void table(File * f, uint64_t where) {
  gpdf_View view;
  if (where >= f->doc->source->size ||
      gpdf_source_view(f->doc->source, f->doc->allocator, where,
          (uint64_t)1 << 22, &view) != GPDF_OK) {
    return;
  }
  const uint8_t * p = view.data;
  const size_t n = view.length;
  /* A section that is an object is a stream. */
  if (digits(p, n, 0) && part_of(f) == 1) {
    own_found(f, "6.1.4", 3);
  }
  if (word_at(p, n, 0, "xref")) {
    size_t at = 4;
    const size_t first = eol(p, n, at);
    at += first;
    if (!first || (at < n && is_space(p[at]))) {
      found(f, "6.1.4", 2);
      while (at < n && is_space(p[at])) {
        at++;
      }
    }
    while (at < n && digits(p, n, at)) {
      at += digits(p, n, at);
      const bool one = at + 1 < n && p[at] == ' ' && digits(p, n, at + 1);
      if (!one) {
        found(f, "6.1.4", 1);
      }
      while (at < n && (p[at] == ' ' || p[at] == 9)) {
        at++;
      }
      const size_t length = digits(p, n, at);
      if (!length || length > 7) {
        break;
      }
      size_t count = 0;
      for (size_t i = 0; i < length; i++) {
        count = 10 * count + (size_t)(p[at + i] - '0');
      }
      at += length;
      while (at < n && is_space(p[at])) {
        at++;
      }
      /* Each entry is 20 bytes. */
      if (count > (n - at) / 20) {
        break;
      }
      at += 20 * count;
      while (at < n && is_space(p[at])) {
        at++;
      }
    }
  }
  gpdf_view_release(&view, f->doc->allocator);
}

/* A literal string from after its `(`: where it ends, and how many bytes. */
static size_t literal(
    const uint8_t * p, size_t n, size_t at, size_t * length) {
  size_t depth = 1;
  size_t count = 0;
  while (at < n) {
    const uint8_t c = p[at++];
    if (c == '\\' && at < n) {
      if (p[at] >= '0' && p[at] <= '7') {
        for (int i = 0; i < 3 && at < n && p[at] >= '0' && p[at] <= '7'; i++) {
          at++;
        }
      }
      else if (is_eol(p[at])) {
        at += eol(p, n, at);
        continue;
      }
      else {
        at++;
      }
    }
    else if (c == '(') {
      depth++;
    }
    else if (c == ')' && !--depth) {
      break;
    }
    count++;
  }
  *length = count;
  return at;
}

/* A hexadecimal string from after its `<`. */
static size_t hexadecimal(File * f, const uint8_t * p, size_t n, size_t at) {
  size_t count = 0;
  bool other = false;
  while (at < n && p[at] != '>') {
    if (!is_space(p[at])) {
      count++;
      other = other || hex(p[at]) < 0;
    }
    at++;
  }
  if (other) {
    found(f, "6.1.6", 2);
  }
  if (count % 2) {
    found(f, "6.1.6", 1);
  }
  if ((count + 1) / 2 > longest(f)) {
    found(f, "6.1.13", 3);
  }
  return at + 1;
}

/* A real number's magnitude against the limits, by its digits: the power of
 * ten of the first that is not zero, and the first eight from there. */
static void real(File * f, const uint8_t * p, size_t length) {
  size_t i = p[0] == '+' || p[0] == '-';
  long point = -1;
  long first = -1;
  long digits = 0;
  uint32_t leading = 0;
  int taken = 0;
  for (; i < length; i++) {
    if (p[i] == '.' && point < 0) {
      point = digits;
    }
    else if (p[i] < '0' || p[i] > '9') {
      return;
    }
    else {
      if (first < 0 && p[i] != '0') {
        first = digits;
      }
      if (first >= 0 && taken < 8) {
        leading = 10 * leading + (uint32_t)(p[i] - '0');
        taken++;
      }
      digits++;
    }
  }
  if (point < 0 || first < 0) {
    return;
  }
  for (; taken < 8; taken++) {
    leading *= 10;
  }
  const long power = point - first - 1;
  /* Part 1's limit is that of its 16.16 arithmetic. */
  if (part_of(f) == 1 &&
      (power > 4 || (power == 4 && leading > 32767000))) {
    found(f, "6.1.13", 2);
  }
  if (power > 38 || (power == 38 && leading > 34030000)) {
    found(f, "6.1.13", 2);
  }
  if (power < -38 || (power == -38 && leading < 11750000)) {
    found(f, "6.1.13", 5);
  }
}

/* A token that is a whole number beyond 32 bits. */
static void number(File * f, const uint8_t * p, size_t length) {
  size_t i = p[0] == '+' || p[0] == '-';
  int64_t value = 0;
  if (i == length) {
    return;
  }
  for (; i < length; i++) {
    if (p[i] < '0' || p[i] > '9') {
      real(f, p, length);
      return;
    }
    if (value <= INT64_C(1) << 40) {
      value = 10 * value + (p[i] - '0');
    }
  }
  if (p[0] == '-' ? value > INT64_C(2147483648) : value > INT32_MAX) {
    found(f, "6.1.13", 1);
  }
}

/* The tokens of an object from `at` to `stream` or `endobj`; returns where
 * that word is, or `n`. */
static size_t skim(File * f, const uint8_t * p, size_t n, size_t at) {
  while (at < n && f->result == GPDF_OK) {
    const uint8_t c = p[at];
    if (is_space(c)) {
      at++;
    }
    else if (c == '%') {
      while (at < n && !is_eol(p[at])) {
        at++;
      }
    }
    else if (c == '(') {
      size_t length = 0;
      at = literal(p, n, at + 1, &length);
      if (length > longest(f)) {
        found(f, "6.1.13", 3);
      }
    }
    else if (c == '<' && at + 1 < n && p[at + 1] == '<') {
      at += 2;
    }
    else if (c == '<') {
      at = hexadecimal(f, p, n, at + 1);
    }
    else if (c == '/') {
      size_t length = 0;
      at++;
      while (at < n && is_regular(p[at])) {
        at += p[at] == '#' && at + 2 < n && hex(p[at + 1]) >= 0 &&
                hex(p[at + 2]) >= 0
            ? 3
            : 1;
        length++;
      }
      if (length > 127) {
        found(f, "6.1.13", 4);
      }
    }
    else if (is_delimiter(c)) {
      at++;
    }
    else {
      const size_t start = at;
      while (at < n && is_regular(p[at])) {
        at++;
      }
      const size_t length = at - start;
      /* An inline image's data is not tokens. */
      if (f->content && length == 2 && !memcmp(p + start, "ID", 2)) {
        while (at + 2 < n &&
            !(is_space(p[at]) && p[at + 1] == 'E' && p[at + 2] == 'I')) {
          at++;
        }
        continue;
      }
      if ((length == 6 && !f->content && !memcmp(p + start, "stream", 6)) ||
          (length == 6 && !f->content && !memcmp(p + start, "endobj", 6))) {
        return start;
      }
      number(f, p + start, length);
    }
  }
  return n;
}

static void object(File * f, const gpdf_Slot * slot, uint64_t offset,
    uint64_t next) {
  const GPDF_Allocator * a = f->doc->allocator;
  const uint64_t size = f->doc->source->size;
  if (offset >= size) {
    return;
  }
  /* One byte before, for the end of line that sets the header off. */
  const uint64_t from = offset ? offset - 1 : 0;
  uint64_t want = (next > offset ? next : size) - from + 16;
  if (want > (uint64_t)1 << 26) {
    want = (uint64_t)1 << 26;
  }
  gpdf_View view;
  if (gpdf_source_view(f->doc->source, a, from, want, &view) != GPDF_OK) {
    f->result = GPDF_ERR_IO;
    return;
  }
  const uint8_t * p = view.data;
  const size_t n = view.length;
  size_t at = (size_t)(offset - from);
  /* An entry may point at the space before its object. */
  while (at < n && is_space(p[at])) {
    at++;
  }
  const size_t first = digits(p, n, at);
  if (!first) {
    gpdf_view_release(&view, a);
    return;
  }
  bool spaced = !at || is_eol(p[at - 1]);
  at += first;
  spaced = spaced && at < n && is_space(p[at]) && digits(p, n, at + 1);
  while (at < n && is_space(p[at])) {
    at++;
  }
  at += digits(p, n, at);
  spaced = spaced && at + 1 < n && is_space(p[at]) && word_at(p, n, at + 1, "obj");
  while (at < n && is_space(p[at])) {
    at++;
  }
  if (!word_at(p, n, at, "obj")) {
    found(f, "6.1.9", 1);
    gpdf_view_release(&view, a);
    return;
  }
  at += 3;
  spaced = spaced && eol(p, n, at);
  size_t end = skim(f, p, n, at);
  if (word_at(p, n, end, "stream")) {
    size_t data = end + 6;
    const bool proper = (data + 1 < n && p[data] == 13 && p[data + 1] == 10) ||
        (data < n && p[data] == 10);
    data += eol(p, n, data);
    if (!proper) {
      found(f, "6.1.7.1", 2);
    }
    const GPDF_Object * stream = NULL;
    const GPDF_Object * length = NULL;
    const GPDF_Ref ref = {slot->number, slot->generation};
    int64_t stated = -1;
    if (gpdf_doc_resolve(f->doc, ref, &stream) == GPDF_OK) {
      const GPDF_Object * d = gpdf_stream_dictionary(stream);
      if (gpdf_dictionary_find(d, "F") || gpdf_dictionary_find(d, "FFilter") ||
          gpdf_dictionary_find(d, "FDecodeParms")) {
        found(f, "6.1.7.1", 3);
      }
      if (gpdf_doc_dictionary_get(f->doc, d, "Length", &length) == GPDF_OK) {
        (void)gpdf_object_integer(length, &stated);
      }
    }
    /* Where `endstream` is: looked for where Length says, then anywhere. */
    size_t after = n;
    if (stated >= 0 && (uint64_t)stated <= n - data) {
      size_t probe = data + (size_t)stated;
      probe += eol(p, n, probe);
      if (word_at(p, n, probe, "endstream")) {
        after = probe;
      }
    }
    if (after == n) {
      found(f, "6.1.7.1", 1);
      for (size_t i = data; i + 9 <= n; i++) {
        if (word_at(p, n, i, "endstream")) {
          after = i;
          break;
        }
      }
    }
    if (after < n) {
      if (after && !is_eol(p[after - 1])) {
        found(f, "6.1.7.1", 2);
      }
      end = skim(f, p, n, after + 9);
    }
  }
  if (word_at(p, n, end, "endobj")) {
    spaced = spaced && end && is_eol(p[end - 1]) &&
        (end + 6 >= n || is_eol(p[end + 6]));
  }
  if (!spaced) {
    found(f, "6.1.9", 1);
  }
  gpdf_view_release(&view, a);
}

typedef struct {
  uint64_t offset;
  const gpdf_Slot * slot;
} Placed;

static int by_offset(const void * a, const void * b) {
  const uint64_t x = ((const Placed *)a)->offset;
  const uint64_t y = ((const Placed *)b)->offset;
  return (x > y) - (x < y);
}

/* Part 1: a linearized file whose main trailer has an ID gives the same one
 * in the first page's trailer. */
static void linearized_id(File * f, const gpdf_Slot * first) {
  const GPDF_Object * object = NULL;
  const GPDF_Ref ref = {first->number, first->generation};
  int64_t length = 0;
  /* One appended to since is no longer linearized: /L says so. */
  if (gpdf_doc_resolve(f->doc, ref, &object) != GPDF_OK ||
      !gpdf_dictionary_find(object, "Linearized") ||
      gpdf_object_integer(gpdf_dictionary_find(object, "L"), &length) !=
          GPDF_OK ||
      (uint64_t)length != f->doc->source->size) {
    return;
  }
  const GPDF_Object * main_id =
      gpdf_dictionary_find(f->doc->oldest_trailer, "ID");
  const GPDF_Object * id =
      gpdf_dictionary_find(gpdf_doc_trailer(f->doc), "ID");
  if (!main_id) {
    return;
  }
  bool same = gpdf_array_count(id) == gpdf_array_count(main_id);
  for (size_t i = 0; same && i < gpdf_array_count(main_id); i++) {
    const uint8_t * a = NULL;
    const uint8_t * b = NULL;
    size_t one = 0;
    size_t other = 0;
    same = gpdf_object_string(gpdf_array_get(id, i), &a, &one) == GPDF_OK &&
        gpdf_object_string(gpdf_array_get(main_id, i), &b, &other) ==
            GPDF_OK &&
        one == other && (!one || !memcmp(a, b, one));
  }
  if (!same) {
    own_found(f, "6.1.3", 4);
  }
}

/* Nothing follows the last end-of-file marker but one end of line. */
static void tail(File * f) {
  const uint64_t size = f->doc->source->size;
  const size_t length = size < 4096 ? (size_t)size : 4096;
  gpdf_View view;
  if (gpdf_source_view(f->doc->source, f->doc->allocator, size - length,
          length, &view) != GPDF_OK) {
    f->result = GPDF_ERR_IO;
    return;
  }
  const uint8_t * end = view.data;
  bool marked = false;
  for (size_t i = view.length; i >= 5 && !marked; i--) {
    if (memcmp(end + i - 5, "%%EOF", 5)) {
      continue;
    }
    const size_t after = view.length - i;
    marked = true;
    if (after > 2 || (after >= 1 && end[i] != '\r' && end[i] != '\n') ||
        (after == 2 && (end[i] != '\r' || end[i + 1] != '\n'))) {
      found(f, "6.1.3", 3);
    }
  }
  if (!marked) {
    found(f, "6.1.3", 3);
  }
  gpdf_view_release(&view, f->doc->allocator);
}

GPDF_Result gpdf_pdfa_check_file(GPDF_Doc * doc, GPDF_CheckReport * report) {
  File f = {doc, report, GPDF_OK, {0, 0}, GPDF_NO_PAGE, false};
  const GPDF_Object * trailer = gpdf_doc_trailer(doc);
  const GPDF_Object * id = gpdf_dictionary_find(trailer, "ID");
  const uint8_t * bytes = NULL;
  size_t first = 0;
  size_t second = 0;
  (void)gpdf_object_string(gpdf_array_get(id, 0), &bytes, &first);
  (void)gpdf_object_string(gpdf_array_get(id, 1), &bytes, &second);
  /* Part 1 asks only that the entry is there. */
  if (part_of(&f) == 1 ? gpdf_object_type(id) != GPDF_OBJECT_ARRAY
                       : !first || !second) {
    found(&f, "6.1.3", 1);
  }
  if (part_of(&f) == 1 && gpdf_dictionary_find(trailer, "XRefStm")) {
    own_found(&f, "6.1.4", 3);
  }
  if (gpdf_dictionary_find(trailer, "Encrypt")) {
    found(&f, "6.1.3", 2);
  }
  if (doc->slot_count > UINT32_C(8388608)) {
    found(&f, "6.1.13", 7);
  }
  /* A document made rather than loaded has no bytes of its own. */
  if (!doc->source || !doc->source->size || doc->own_bytes) {
    return f.result;
  }
  header(&f);
  tail(&f);
  for (size_t i = 0; i < doc->section_count; i++) {
    table(&f, doc->sections[i]);
  }
  const GPDF_Allocator * a = doc->allocator;
  Placed * placed = a->malloc_fn(
      a->ctx, (doc->slot_count ? doc->slot_count : 1) * sizeof *placed);
  if (!placed) {
    return GPDF_ERR_OOM;
  }
  size_t count = 0;
  for (size_t i = 0; i < doc->slot_count; i++) {
    GPDF_Entry entry;
    if (gpdf_doc_entry(doc, doc->slots[i].number, &entry) == GPDF_OK &&
        entry.kind == GPDF_ENTRY_OFFSET) {
      placed[count].offset = entry.offset;
      placed[count++].slot = &doc->slots[i];
    }
  }
  qsort(placed, count, sizeof *placed, by_offset);
  if (part_of(&f) == 1 && count && doc->oldest_trailer) {
    linearized_id(&f, placed[0].slot);
  }
  for (size_t i = 0; i < count && f.result == GPDF_OK; i++) {
    f.at.number = placed[i].slot->number;
    f.at.generation = placed[i].slot->generation;
    object(&f, placed[i].slot, placed[i].offset,
        i + 1 < count ? placed[i + 1].offset : 0);
  }
  a->free_fn(a->ctx, placed);
  return f.result;
}

GPDF_Result gpdf_pdfa_check_tokens(GPDF_Doc * doc, GPDF_CheckReport * report,
    const uint8_t * data, size_t length, GPDF_Ref at, size_t page) {
  File f = {doc, report, GPDF_OK, at, page, true};
  (void)skim(&f, data, length, 0);
  return f.result;
}
