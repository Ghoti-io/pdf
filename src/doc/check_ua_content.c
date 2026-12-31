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
 * PDF/UA-1's rules about what the pages draw: each thing drawn belongs to an
 * element of the structure tree or is marked as an artifact, and each piece of
 * text has a language.  A form is read where it is painted, so what it draws
 * takes from there whether it is tagged or an artifact; the language of the
 * painting content does not reach into it.
 *
 * PDF/UA-2's check reads the pages the same way and asks less of them: that
 * everything drawn is tagged or an artifact, and what a property list says.
 */

#include "check_ua_internal.h"
#include "pdfa_internal.h"
#include <ghoti.io/pdf/content.h>
#include <ghoti.io/pdf/filter.h>
#include <ghoti.io/pdf/page.h>
#include <stdlib.h>
#include <string.h>

#define MOST_OPEN 256
#define MOST_FORMS 64
/* A form with no resources of its own takes its caller's, and is read again
 * under as many as this. */
#define MOST_UNDER 4

/* What a marked-content sequence passes to what is inside it. */
typedef struct {
  bool artifact; /* Marked as one, here or outside. */
  bool tagged;   /* Belongs to a structure element. */
  bool lang;     /* A language is stated. */
} Mark;

/* What is known of a form, kept at its object number. */
typedef struct {
  const GPDF_Object * under[MOST_UNDER]; /* The callers' resources. */
  uint8_t read[MOST_UNDER]; /* A bit for each way it has been read in each. */
  uint8_t paints;           /* Up to 2. */
} Form;

typedef struct {
  gpdf_Ua * ua;
  Form * forms; /* One for each object number there can be. */
  uint32_t limit;
  uint32_t reading[MOST_FORMS]; /* The forms being read, outermost first. */
  size_t depth;
  size_t page;
} Pages;

/* The stream being read. */
typedef struct {
  GPDF_Ref at;
  const GPDF_Object * resources;
  const GPDF_Object * parents; /* The elements of its MCIDs, or NULL. */
} Stream;

static void read_content(Pages * p, const Stream * s, const void * data,
    size_t length, Mark outer);

/* A rule of PDF/UA-1's; PDF/UA-2's check is not asked it. */
static void found(Pages * p, const Stream * s, const char * clause, int test) {
  if (!p->ua->two) {
    gpdf_ua_found(p->ua, clause, test, s->at, p->page);
  }
}

/* The parent tree's array for a stream that has StructParents. */
static const GPDF_Object * parents_of(
    gpdf_Ua * ua, const GPDF_Object * holder) {
  int64_t key = 0;
  if (gpdf_object_integer(
          gpdf_ua_get(ua, holder, "StructParents"), &key) != GPDF_OK) {
    return NULL;
  }
  const GPDF_Object * list =
      gpdf_ua_resolve(ua, gpdf_ua_parent(ua, key));
  return gpdf_object_type(list) == GPDF_OBJECT_ARRAY ? list : NULL;
}

/* An entry of a resource category by the name an operand gives, as
 * written. */
static const GPDF_Object * resource(Pages * p, const Stream * s,
    const char * category, const GPDF_Object * name) {
  const uint8_t * bytes = NULL;
  size_t length = 0;
  if (gpdf_object_name(name, &bytes, &length) != GPDF_OK) {
    return NULL;
  }
  return gpdf_dictionary_find_bytes(
      gpdf_ua_get(p->ua, s->resources, category), bytes, length);
}

/* A marked-content sequence opens: what it says, added to what is outside. */
static Mark open_sequence(Pages * p, const Stream * s,
    const GPDF_Operation * op, Mark outer) {
  Mark mark = outer;
  const bool artifact =
      op->count && gpdf_name_is(op->operands[0], "Artifact");
  const bool span = op->count && gpdf_name_is(op->operands[0], "Span");
  const GPDF_Object * properties = NULL;
  if (!strcmp(op->name, "BDC") && op->count > 1) {
    properties = gpdf_object_type(op->operands[1]) == GPDF_OBJECT_NAME
        ? gpdf_ua_resolve(
              p->ua, resource(p, s, "Properties", op->operands[1]))
        : op->operands[1];
  }
  int64_t mcid = 0;
  if (gpdf_object_integer(
          gpdf_ua_get(p->ua, properties, "MCID"), &mcid) == GPDF_OK &&
      mcid >= 0 && (uint64_t)mcid < gpdf_array_count(s->parents)) {
    gpdf_UaElement element;
    if (gpdf_ua_element(
            p->ua, gpdf_array_get(s->parents, (size_t)mcid), &element)) {
      mark.tagged = true;
      mark.lang = mark.lang || element.lang;
    }
  }
  mark.artifact = mark.artifact || artifact;
  mark.lang =
      gpdf_ua_language(p->ua, properties, s->at, p->page) || mark.lang;
  if (artifact && mark.tagged) {
    found(p, s, "7.1", 1);
  }
  if (mark.tagged && mark.artifact) {
    found(p, s, "7.1", 2);
  }
  static const char * const texts[] = {"ActualText", "Alt", "E"};
  for (int i = 0; p->ua->two && i < 2; i++) {
    if (gpdf_pdfa_private_use(gpdf_ua_get(p->ua, properties, texts[i]))) {
      gpdf_ua_found(p->ua, "8.4.3", 2 + i, s->at, p->page);
    }
  }
  for (int i = 0; span && i < 3; i++) {
    if (gpdf_object_type(gpdf_ua_get(p->ua, properties, texts[i])) ==
            GPDF_OBJECT_STRING &&
        !mark.lang && !p->ua->catalog_lang) {
      found(p, s, "7.2", 30 + i);
    }
  }
  return mark;
}

/* Something is drawn. */
static void drawn(Pages * p, const Stream * s, Mark mark) {
  if (!mark.tagged && !mark.artifact) {
    gpdf_ua_found(p->ua, p->ua->two ? "8.2.2" : "7.1", p->ua->two ? 1 : 3,
        s->at, p->page);
  }
}

/* A form XObject is painted. */
static void paint_form(Pages * p, const Stream * s,
    const GPDF_Object * written, const GPDF_Object * form, Mark mark) {
  GPDF_Ref ref = {0, 0};
  if (gpdf_object_reference(written, &ref) != GPDF_OK ||
      ref.number >= p->limit) {
    return;
  }
  Mark inside = {mark.artifact, mark.tagged, false};
  int64_t key = 0;
  gpdf_UaElement element;
  /* A form may be one content item of an element as a whole. */
  if (gpdf_object_integer(
          gpdf_ua_get(p->ua, form, "StructParent"), &key) == GPDF_OK &&
      gpdf_ua_element(p->ua, gpdf_ua_parent(p->ua, key), &element)) {
    inside.tagged = true;
  }
  Form * had = &p->forms[ref.number];
  /* 7.20: its MCIDs can stand for one place only. */
  if (!p->ua->two && had->paints < 2 && ++had->paints == 2 &&
      gpdf_ua_entry(form, "StructParents")) {
    gpdf_ua_found(p->ua, "7.20", 2, ref, p->page);
  }
  /* Read once for each of the ways it can be painted. */
  const uint8_t way = (uint8_t)(1u << (inside.artifact + 2 * inside.tagged));
  const GPDF_Object * own = gpdf_ua_get(p->ua, form, "Resources");
  const GPDF_Object * under = own ? own : s->resources;
  size_t slot = 0;
  while (slot < MOST_UNDER && had->read[slot] && had->under[slot] != under) {
    slot++;
  }
  if (slot == MOST_UNDER || (had->read[slot] & way) || p->depth == MOST_FORMS) {
    return;
  }
  for (size_t i = 0; i < p->depth; i++) {
    if (p->reading[i] == ref.number) {
      return;
    }
  }
  had->under[slot] = under;
  had->read[slot] |= way;
  const Stream inner = {ref, under, parents_of(p->ua, form)};
  GPDF_Decoded decoded;
  memset(&decoded, 0, sizeof decoded);
  if (!gpdf_ua_failed(
          p->ua, gpdf_doc_stream_decode(p->ua->doc, form, &decoded))) {
    p->reading[p->depth++] = ref.number;
    read_content(p, &inner, decoded.data, decoded.length, inside);
    p->depth--;
  }
  gpdf_decoded_clear(&decoded, gpdf_doc_allocator(p->ua->doc));
}

static bool is_one(const char * name, const char * const * names) {
  for (; *names; names++) {
    if (!strcmp(name, *names)) {
      return true;
    }
  }
  return false;
}

static bool opens(const char * name) {
  return !strcmp(name, "BMC") || !strcmp(name, "BDC");
}

/* Which of a stream's marked-content sequences are closed, in the order they
 * open; NULL when there is none or memory has run out. */
static bool * closed_sequences(
    Pages * p, const void * data, size_t length, size_t * count) {
  const GPDF_Allocator * a = gpdf_doc_allocator(p->ua->doc);
  GPDF_Content * content = NULL;
  *count = 0;
  if (gpdf_ua_failed(p->ua,
          gpdf_content_create(a, NULL, NULL, data, length, &content))) {
    return NULL;
  }
  bool * closed = NULL;
  size_t * open = NULL;
  size_t room = 0, depth = 0;
  GPDF_Operation op;
  while (p->ua->result == GPDF_OK &&
      !gpdf_ua_failed(p->ua, gpdf_content_next(content, &op)) && op.name) {
    if (opens(op.name)) {
      if (*count == room) {
        const size_t more = room ? room * 2 : 32;
        bool * flags = a->realloc_fn(a->ctx, closed, more * sizeof *flags);
        closed = flags ? flags : closed;
        size_t * held =
            flags ? a->realloc_fn(a->ctx, open, more * sizeof *held) : NULL;
        open = held ? held : open;
        if (!held) {
          p->ua->result = GPDF_ERR_OOM;
          break;
        }
        room = more;
      }
      closed[*count] = false;
      open[depth++] = (*count)++;
    }
    else if (!strcmp(op.name, "EMC") && depth) {
      closed[open[--depth]] = true;
    }
  }
  a->free_fn(a->ctx, open);
  gpdf_content_destroy(content);
  return closed;
}

static void read_content(Pages * p, const Stream * s, const void * data,
    size_t length, Mark outer) {
  GPDF_Content * content = NULL;
  if (gpdf_ua_failed(p->ua,
          gpdf_content_create(gpdf_doc_allocator(p->ua->doc), NULL, NULL,
              data, length, &content))) {
    return;
  }
  static const char * const paints[] = {
      "S", "s", "f", "F", "f*", "B", "B*", "b", "b*", "sh", NULL};
  static const char * const shows[] = {"Tj", "TJ", "'", "\"", NULL};
  Mark open[MOST_OPEN];
  size_t depth = 0, past = 0;
  open[0] = outer;
  size_t sequences = 0, next = 0;
  bool * closed = closed_sequences(p, data, length, &sequences);
  GPDF_Operation op;
  while (p->ua->result == GPDF_OK &&
      !gpdf_ua_failed(p->ua, gpdf_content_next(content, &op)) && op.name) {
    if (opens(op.name)) {
      /* A sequence with no EMC is not one: what follows is not in it. */
      if (next >= sequences || !closed[next++]) {
        continue;
      }
      const Mark mark = open_sequence(p, s, &op, open[depth]);
      if (depth + 1 < MOST_OPEN) {
        open[++depth] = mark;
      }
      else {
        past++;
      }
    }
    else if (!strcmp(op.name, "EMC")) {
      if (past) {
        past--;
      }
      else {
        depth -= depth > 0;
      }
    }
    else if (is_one(op.name, shows)) {
      drawn(p, s, open[depth]);
      if (!open[depth].lang && !p->ua->catalog_lang) {
        found(p, s, "7.2", 34);
      }
    }
    else if (op.image || is_one(op.name, paints)) {
      drawn(p, s, open[depth]);
    }
    else if (!strcmp(op.name, "Do") && op.count) {
      const GPDF_Object * written =
          resource(p, s, "XObject", op.operands[0]);
      const GPDF_Object * object = gpdf_ua_resolve(p->ua, written);
      const GPDF_Object * subtype = gpdf_ua_get(p->ua, object, "Subtype");
      if (gpdf_name_is(subtype, "Image")) {
        drawn(p, s, open[depth]);
      }
      else if (gpdf_name_is(subtype, "Form") &&
          gpdf_object_type(object) == GPDF_OBJECT_STREAM) {
        paint_form(p, s, written, object, open[depth]);
      }
    }
  }
  gpdf_doc_allocator(p->ua->doc)->free_fn(
      gpdf_doc_allocator(p->ua->doc)->ctx, closed);
  gpdf_content_destroy(content);
}

void gpdf_ua_check_content(gpdf_Ua * ua) {
  Pages p;
  memset(&p, 0, sizeof p);
  p.ua = ua;
  size_t pages = 0;
  if (gpdf_ua_failed(ua, gpdf_doc_page_count(ua->doc, &pages))) {
    return;
  }
  const GPDF_Allocator * a = ua->doc->allocator;
  p.limit = gpdf_doc_object_limit(ua->doc);
  p.forms = a->calloc_fn(a->ctx, (size_t)p.limit + 1, sizeof *p.forms);
  if (!p.forms) {
    ua->result = GPDF_ERR_OOM;
    return;
  }
  for (p.page = 0; p.page < pages && ua->result == GPDF_OK; p.page++) {
    GPDF_Page page;
    if (gpdf_ua_failed(ua, gpdf_doc_page(ua->doc, p.page, &page))) {
      continue;
    }
    const Stream stream = {page.ref, gpdf_ua_resolve(ua, page.resources),
        parents_of(ua, page.dictionary)};
    const Mark none = {false, false, false};
    GPDF_Decoded decoded;
    memset(&decoded, 0, sizeof decoded);
    if (!gpdf_ua_failed(ua,
            gpdf_doc_page_content(ua->doc, &page,
                gpdf_doc_allocator(ua->doc), &decoded))) {
      read_content(&p, &stream, decoded.data, decoded.length, none);
    }
    gpdf_decoded_clear(&decoded, gpdf_doc_allocator(ua->doc));
  }
  a->free_fn(a->ctx, p.forms);
}
