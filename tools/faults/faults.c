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
 * The planted-fault gate.  Each good file of a list is damaged one way at a
 * time, and the damaged copy must give every object the original gives.
 *
 * A file is good when it loads strictly and every object in it reads.  A
 * stream is compared without its `/Length`, which one fault damages, and
 * cross-reference streams are left out, being part of what is damaged.  One line
 * is printed for each fault: how many good files it could be planted in, how
 * many gave every object back, and how many did not load.  With `-v`, each file
 * that falls short is named.
 */

#include <ghoti.io/pdf/pdf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Bytes {
  uint8_t * data;
  size_t length;
} Bytes;

/* The last place a word is, or the length if it is nowhere. */
static size_t last(const Bytes * b, const char * word) {
  size_t n = strlen(word);
  size_t i;
  for (i = b->length >= n ? b->length - n + 1 : 0; i-- > 0;) {
    if (!memcmp(b->data + i, word, n)) {
      return i;
    }
  }
  return b->length;
}

static size_t next(const Bytes * b, size_t from, const char * word) {
  size_t n = strlen(word);
  size_t i;
  for (i = from; i + n <= b->length; i++) {
    if (!memcmp(b->data + i, word, n)) {
      return i;
    }
  }
  return b->length;
}

static int digit(uint8_t c) {
  return c >= '0' && c <= '9';
}

/* next(), passing over stream data: a fault is planted in the file's
 * structure, not in what its streams hold. */
static size_t outside(const Bytes * b, size_t from, const char * word) {
  size_t at = next(b, from, word);
  for (;;) {
    size_t open = next(b, from, "stream");
    while (open < b->length &&
        ((open >= 3 && !memcmp(b->data + open - 3, "end", 3)) ||
            (open + 6 < b->length && b->data[open + 6] != '\r' &&
                b->data[open + 6] != '\n'))) {
      open = next(b, open + 6, "stream");
    }
    if (open >= at) {
      return at;
    }
    from = next(b, open + 6, "endstream");
    if (from >= at) {
      at = next(b, from, word);
    }
    from = from + 9 < b->length ? from + 9 : b->length;
  }
}

/* The byte the last `startxref` means, and where its digits are.  Offsets are
 * counted from the header. */
static int startxref(const Bytes * b, size_t * digits, size_t * count,
    size_t * offset) {
  size_t at = last(b, "startxref");
  if (at == b->length) {
    return 0;
  }
  at += 9;
  while (at < b->length && !digit(b->data[at])) {
    at++;
  }
  *digits = at;
  *offset = 0;
  while (at < b->length && digit(b->data[at]) && *offset < b->length) {
    *offset = *offset * 10 + (size_t)(b->data[at++] - '0');
  }
  *count = at - *digits;
  *offset += next(b, 0, "%PDF-") < b->length ? next(b, 0, "%PDF-") : 0;
  return *count > 0;
}

/* A copy of `b` with `extra` bytes of room at `at`. */
static Bytes widened(const Bytes * b, size_t at, const char * extra) {
  size_t n = strlen(extra);
  Bytes out = {malloc(b->length + n), b->length + n};
  if (!out.data) {
    abort();
  }
  memcpy(out.data, b->data, at);
  memcpy(out.data + at, extra, n);
  memcpy(out.data + at + n, b->data + at, b->length - at);
  return out;
}

/*
 * Each fault changes a copy of the file, or returns no data where the file has
 * nothing to damage that way.
 */
static Bytes copy(const Bytes * b) {
  return widened(b, 0, "");
}

static const Bytes none = {NULL, 0};

static Bytes junk_before(const Bytes * b) {
  return widened(b, 0, "HTTP/1.1 200 OK\r\nContent-Type: a/b\r\n\r\n");
}

static Bytes header_gone(const Bytes * b) {
  size_t at = next(b, 0, "%PDF-");
  Bytes out;
  if (at == b->length) {
    return none;
  }
  out = copy(b);
  memcpy(out.data + at, "     ", 5);
  return out;
}

static Bytes startxref_gone(const Bytes * b) {
  size_t at = last(b, "startxref");
  Bytes out;
  if (at == b->length) {
    return none;
  }
  out = copy(b);
  memset(out.data + at, ' ', 9);
  return out;
}

static Bytes startxref_wrong(const Bytes * b) {
  size_t digits;
  size_t count;
  size_t offset;
  Bytes out;
  if (!startxref(b, &digits, &count, &offset)) {
    return none;
  }
  out = copy(b);
  memset(out.data + digits, '0', count);
  out.data[digits + count - 1] = '9';
  return out;
}

static Bytes section_garbled(const Bytes * b) {
  size_t digits;
  size_t count;
  size_t offset;
  Bytes out;
  if (!startxref(b, &digits, &count, &offset) || offset + 6 > b->length) {
    return none;
  }
  out = copy(b);
  memcpy(out.data + offset, "@@@@@@", 6);
  return out;
}

/* Bytes added after the header: every offset is now short. */
static Bytes offsets_shifted(const Bytes * b) {
  size_t at = next(b, 0, "%PDF-");
  while (at < b->length && b->data[at] != '\n' && b->data[at] != '\r') {
    at++;
  }
  if (at == b->length) {
    return none;
  }
  return widened(b, at + 1, "%shifted\n%shifted\n");
}

/* Every in-use entry of every table points one byte late. */
static Bytes entries_wrong(const Bytes * b) {
  Bytes out = copy(b);
  size_t changed = 0;
  size_t i;
  for (i = 10; i + 8 < out.length; i++) {
    /* `0000000017 00000 n` */
    if (out.data[i] == ' ' && out.data[i + 6] == ' ' &&
        out.data[i + 7] == 'n' && digit(out.data[i - 1]) &&
        digit(out.data[i - 10]) && digit(out.data[i + 1])) {
      out.data[i - 1] =
          (uint8_t)(out.data[i - 1] == '9' ? '8' : out.data[i - 1] + 1);
      changed++;
    }
  }
  if (!changed) {
    free(out.data);
    return none;
  }
  return out;
}

static Bytes tail_gone(const Bytes * b) {
  size_t digits;
  size_t count;
  size_t offset;
  Bytes out;
  if (!startxref(b, &digits, &count, &offset) || offset >= b->length ||
      offset < b->length / 2) {
    return none;
  }
  out = copy(b);
  out.length = offset;
  return out;
}

/*
 * Every direct `/Length` says another number: with `longer`, all nines;
 * otherwise 1, where it was more than 2.
 */
static Bytes lengths(const Bytes * b, int longer) {
  Bytes out = copy(b);
  size_t changed = 0;
  size_t at;
  for (at = outside(b, 0, "/Length "); at < b->length;
       at = outside(b, at + 8, "/Length ")) {
    size_t i = at + 8;
    size_t end;
    while (i < out.length && digit(out.data[i])) {
      i++;
    }
    end = i;
    while (i < out.length && (out.data[i] == ' ' || out.data[i] == '\r' ||
                                 out.data[i] == '\n')) {
      i++;
    }
    /* Not a reference. */
    if (end == at + 8 || i >= out.length || digit(out.data[i])) {
      continue;
    }
    if (longer) {
      memset(out.data + at + 8, '9', end - at - 8);
    }
    else if (end - at == 9 && out.data[at + 8] <= '2') {
      continue;
    }
    else {
      memset(out.data + at + 8, ' ', end - at - 8);
      out.data[at + 8] = '1';
    }
    changed++;
  }
  if (!changed) {
    free(out.data);
    return none;
  }
  return out;
}

static Bytes lengths_long(const Bytes * b) {
  return lengths(b, 1);
}

static Bytes lengths_short(const Bytes * b) {
  return lengths(b, 0);
}

static Bytes endobj_gone(const Bytes * b) {
  Bytes out = copy(b);
  size_t at;
  for (at = outside(b, 0, "endobj"); at < b->length;
       at = outside(b, at + 6, "endobj")) {
    memset(out.data + at, ' ', 6);
  }
  return out;
}

static const struct {
  const char * name;
  Bytes (*plant)(const Bytes *);
} faults[] = {
    {"junk-before", junk_before},
    {"header-gone", header_gone},
    {"startxref-gone", startxref_gone},
    {"startxref-wrong", startxref_wrong},
    {"section-garbled", section_garbled},
    {"offsets-shifted", offsets_shifted},
    {"entries-wrong", entries_wrong},
    {"tail-gone", tail_gone},
    {"lengths-long", lengths_long},
    {"lengths-short", lengths_short},
    {"endobj-gone", endobj_gone},
};
#define FAULTS (sizeof faults / sizeof *faults)

/* What a good file holds: a digest for each object number that has one. */
typedef struct Good {
  uint32_t * numbers;
  uint16_t * generations;
  uint8_t (*digests)[GPDF_OBJECT_DIGEST_BYTES];
  size_t count;
} Good;

static GPDF_Result resolve(
    GPDF_Doc * doc, GPDF_Ref ref, const GPDF_Object ** out) {
  GPDF_Result result = gpdf_doc_resolve(doc, ref, out);
  if (result == GPDF_ERR_LIMIT && gpdf_doc_trim(doc) == GPDF_OK) {
    result = gpdf_doc_resolve(doc, ref, out);
  }
  return result;
}

/* A digest of an object, less a stream's `/Length`. */
static GPDF_Result fingerprint(
    const GPDF_Object * object, uint8_t digest[GPDF_OBJECT_DIGEST_BYTES]) {
  GPDF_Arena * arena = NULL;
  const GPDF_Object ** keys;
  const GPDF_Object ** values;
  const GPDF_Object * made = NULL;
  const GPDF_Object * dictionary;
  const uint8_t * data = NULL;
  size_t length = 0;
  size_t count = 0;
  size_t n;
  size_t i;
  GPDF_Result result;

  if (gpdf_object_type(object) != GPDF_OBJECT_STREAM) {
    return gpdf_object_digest(NULL, object, digest);
  }
  dictionary = gpdf_stream_dictionary(object);
  n = gpdf_dictionary_count(dictionary);
  keys = calloc(n + 1, sizeof *keys);
  values = calloc(n + 1, sizeof *values);
  result = gpdf_arena_create(NULL, &arena);
  if (!keys || !values || result != GPDF_OK) {
    abort();
  }
  for (i = 0; i < n; i++) {
    const uint8_t * name = NULL;
    size_t name_length = 0;
    (void)gpdf_object_name(
        gpdf_dictionary_key(dictionary, i), &name, &name_length);
    if (name_length != 6 || memcmp(name, "Length", 6)) {
      keys[count] = gpdf_dictionary_key(dictionary, i);
      values[count++] = gpdf_dictionary_value(dictionary, i);
    }
  }
  result = gpdf_stream_data(object, &data, &length);
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(arena, keys, values, count, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_stream(arena, made, data, length, &made);
  }
  if (result == GPDF_OK) {
    result = gpdf_object_digest(NULL, made, digest);
  }
  gpdf_arena_destroy(arena);
  free((void *)keys);
  free((void *)values);
  return result;
}

static int is_xref(const GPDF_Object * object) {
  const uint8_t * name = NULL;
  size_t length = 0;
  return gpdf_object_type(object) == GPDF_OBJECT_STREAM &&
      gpdf_object_name(gpdf_dictionary_find(object, "Type"), &name, &length) ==
          GPDF_OK &&
      length == 4 && !memcmp(name, "XRef", 4);
}

static GPDF_Result load(const Bytes * b, bool strict, GPDF_Source ** source,
    GPDF_Doc ** doc) {
  GPDF_LoadOptions options = {0};
  GPDF_Result result =
      gpdf_source_create_memory(NULL, b->data, b->length, source);
  options.strict = strict;
  if (result == GPDF_OK) {
    result = gpdf_doc_load(NULL, *source, &options, doc);
  }
  return result;
}

static int read_good(const Bytes * b, Good * good) {
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  int ok = load(b, true, &source, &doc) == GPDF_OK &&
      !gpdf_doc_is_encrypted(doc) && !gpdf_doc_is_repaired(doc);
  uint32_t limit = ok ? gpdf_doc_object_limit(doc) : 0;
  uint32_t n;

  memset(good, 0, sizeof *good);
  if (ok) {
    good->numbers = calloc((size_t)limit + 1, sizeof *good->numbers);
    good->generations = calloc((size_t)limit + 1, sizeof *good->generations);
    good->digests = calloc((size_t)limit + 1, sizeof *good->digests);
    if (!good->numbers || !good->generations || !good->digests) {
      abort();
    }
  }
  for (n = 1; ok && n < limit; n++) {
    GPDF_Entry entry;
    GPDF_Ref ref = {n, 0};
    const GPDF_Object * object = NULL;
    if (gpdf_doc_entry(doc, n, &entry) != GPDF_OK ||
        entry.kind == GPDF_ENTRY_FREE) {
      continue;
    }
    ref.generation = entry.generation;
    ok = resolve(doc, ref, &object) == GPDF_OK;
    if (ok && is_xref(object)) {
      continue;
    }
    ok = ok && fingerprint(object, good->digests[good->count]) == GPDF_OK;
    good->numbers[good->count] = n;
    good->generations[good->count] = entry.generation;
    good->count += (size_t)ok;
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  return ok;
}

static void free_good(Good * good) {
  free(good->numbers);
  free(good->generations);
  free(good->digests);
}

/* 0: did not load; 1: loaded, an object differs; 2: every object the same. */
static int recovered(
    const Bytes * b, const Good * good, uint32_t * differs) {
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  int verdict = 0;
  size_t i;

  if (load(b, false, &source, &doc) == GPDF_OK) {
    verdict = 2;
    for (i = 0; verdict == 2 && i < good->count; i++) {
      GPDF_Ref ref = {good->numbers[i], good->generations[i]};
      const GPDF_Object * object = NULL;
      uint8_t digest[GPDF_OBJECT_DIGEST_BYTES];
      if (resolve(doc, ref, &object) != GPDF_OK ||
          fingerprint(object, digest) != GPDF_OK ||
          memcmp(digest, good->digests[i], sizeof digest)) {
        verdict = 1;
        *differs = ref.number;
      }
    }
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  return verdict;
}

static Bytes read_file(const char * path) {
  FILE * file = fopen(path, "rb");
  Bytes b = {NULL, 0};
  long size;
  if (!file || fseek(file, 0, SEEK_END) || (size = ftell(file)) < 0 ||
      fseek(file, 0, SEEK_SET)) {
    fprintf(stderr, "faults: cannot read %s\n", path);
    exit(2);
  }
  b.length = (size_t)size;
  b.data = malloc(b.length + 1);
  if (!b.data || fread(b.data, 1, b.length, file) != b.length) {
    fprintf(stderr, "faults: cannot read %s\n", path);
    exit(2);
  }
  fclose(file);
  return b;
}

int main(int argc, char * argv[]) {
  unsigned long planted[FAULTS] = {0};
  unsigned long whole[FAULTS] = {0};
  unsigned long refused[FAULTS] = {0};
  unsigned long good_files = 0;
  unsigned long files = 0;
  int verbose = argc > 1 && !strcmp(argv[1], "-v");
  char path[4096];
  FILE * list;
  size_t f;

  if (argc != 2 + verbose || !(list = fopen(argv[argc - 1], "r"))) {
    fprintf(stderr, "usage: faults [-v] LIST\n");
    return 2;
  }
  while (fgets(path, sizeof path, list)) {
    Bytes original;
    Good good;
    path[strcspn(path, "\n")] = '\0';
    original = read_file(path);
    files++;
    if (read_good(&original, &good)) {
      good_files++;
      for (f = 0; f < FAULTS; f++) {
        Bytes damaged = faults[f].plant(&original);
        uint32_t differs = 0;
        int verdict;
        if (!damaged.data) {
          continue;
        }
        verdict = recovered(&damaged, &good, &differs);
        planted[f]++;
        whole[f] += verdict == 2;
        refused[f] += verdict == 0;
        if (verbose && verdict != 2) {
          printf("  %s %s %u %s\n", faults[f].name,
              verdict ? "differs" : "refused", differs, path);
        }
        free(damaged.data);
      }
    }
    free_good(&good);
    free(original.data);
  }
  fclose(list);
  printf("%-16s %6s %6s %7s\n", "fault", "files", "whole", "refused");
  printf("good files: %lu of %lu\n", good_files, files);
  for (f = 0; f < FAULTS; f++) {
    printf("%-16s %6lu %6lu %7lu\n", faults[f].name, planted[f], whole[f],
        refused[f]);
  }
  return 0;
}
