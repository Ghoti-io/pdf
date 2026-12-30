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
 * Signing: the field and signature dictionary are added to the document, which
 * is saved by appending with zeros where the message goes, and `/ByteRange`
 * and `/Contents` are then written over in place.
 */

#include <ghoti.io/pdf/sign.h>

#include <ghoti.io/pdf/edit.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/object.h>
#include <ghoti.io/pdf/save.h>

#include <ghoti.io/chron/calendar.h>
#include <ghoti.io/certificate/crl.h>
#include <ghoti.io/certificate/ocsp.h>
#include <ghoti.io/certificate/x509.h>
#include <ghoti.io/certificate/tsp.h>
#include <ghoti.io/security/random.h>
#include <ghoti.io/security/sha256.h>

#include "../object/internal.h"
#include "assemble.h"
#include "date.h"
#include "doc.h"
#include "form.h"
#include "shared.h"

#include <stdio.h>
#include <string.h>

/* What `/ByteRange` holds until it is known: ten digits each. */
#define UNKNOWN INT64_C(9999999999)

#define MOST_ENTRIES 12

typedef struct Made {
  GPDF_Doc * doc;
  GPDF_Arena * arena;
  const GPDF_Object * keys[MOST_ENTRIES];
  const GPDF_Object * values[MOST_ENTRIES];
  size_t count;
  GPDF_Result result;
} Made;

static const GPDF_Object * a_name(Made * m, const char * name) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_name(m->arena, name, strlen(name), &made);
  }
  return made;
}

static const GPDF_Object * an_integer(Made * m, int64_t value) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_integer(m->arena, value, &made);
  }
  return made;
}

static const GPDF_Object * a_reference(Made * m, GPDF_Ref ref) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_reference(m->arena, ref, &made);
  }
  return made;
}

static const GPDF_Object * an_array(
    Made * m, const GPDF_Object * const * items, size_t count) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_array(m->arena, items, count, &made);
  }
  return made;
}

static void entry(Made * m, const char * key, const GPDF_Object * value) {
  if (m->result == GPDF_OK && m->count < MOST_ENTRIES) {
    m->keys[m->count] = a_name(m, key);
    m->values[m->count] = value;
    m->count++;
  }
}

static void text_entry(Made * m, const char * key, const char * text) {
  const GPDF_Object * made = NULL;
  if (text && m->result == GPDF_OK) {
    m->result =
        gpdf_text_object(m->doc, m->arena, text, strlen(text), &made);
    entry(m, key, made);
  }
}

static const GPDF_Object * a_dictionary(Made * m) {
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_object_new_dictionary(
        m->arena, m->keys, m->values, m->count, &made);
  }
  m->count = 0;
  return made;
}

static GPDF_Result change(Made * m, GPDF_Ref ref, const char * key,
    const GPDF_Object * value) {
  const char * const keys[] = {key};
  const GPDF_Object * object = NULL;
  const GPDF_Object * made = NULL;
  if (m->result == GPDF_OK) {
    m->result = gpdf_doc_resolve(m->doc, ref, &object);
  }
  if (m->result == GPDF_OK) {
    m->result = gpdf_dictionary_with(
        m->doc, m->arena, object, keys, &value, 1, &made);
  }
  if (m->result == GPDF_OK) {
    m->result = gpdf_doc_set(m->doc, ref, made);
  }
  return m->result;
}

/* What the document's signatures allow: none may forbid change, and none may
 * precede one that certifies. */
static GPDF_Result check_signed(
    GPDF_Doc * doc, const GPDF_SignOptions * o, bool * certified) {
  /* A document time-stamp changes nothing a certification protects (PAdES). */
  if (o->format == GPDF_SIGNATURE_TIMESTAMP) {
    return GPDF_OK;
  }
  size_t count = 0;
  GPDF_Result result = gpdf_doc_signature_count(doc, &count);
  if (result == GPDF_OK && o->certify && count) {
    result = GPDF_ERR_INVALID;
  }
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    GPDF_Signature signature;
    result = gpdf_doc_signature(doc, i, &signature);
    *certified = *certified || (result == GPDF_OK && signature.permits);
    if (result == GPDF_OK && signature.permits == 1) {
      result = GPDF_ERR_UNSUPPORTED;
    }
  }
  return result;
}

/* A widget's `/Rect`, its corners in order; all zero where it has none. */
static GPDF_Result rectangle(
    GPDF_Doc * doc, const GPDF_Object * widget, GPDF_Rect * rect) {
  const GPDF_Object * array = NULL;
  double side[4] = {0, 0, 0, 0};
  GPDF_Result result = gpdf_doc_entry_of(doc, widget, "Rect", &array);
  for (size_t i = 0; result == GPDF_OK && i < 4 &&
       gpdf_array_count(array) == 4;
       i++) {
    const GPDF_Object * item = gpdf_array_get(array, i);
    GPDF_Ref ref;
    if (gpdf_object_reference(item, &ref) == GPDF_OK) {
      result = gpdf_doc_resolve(doc, ref, &item);
    }
    if (result == GPDF_OK) {
      (void)gpdf_object_number(item, &side[i]);
    }
  }
  rect->left = side[0] < side[2] ? side[0] : side[2];
  rect->right = side[0] < side[2] ? side[2] : side[0];
  rect->bottom = side[1] < side[3] ? side[1] : side[3];
  rect->top = side[1] < side[3] ? side[3] : side[1];
  return result;
}

/* The field to be signed, made where there is none of the name. */
static GPDF_Result field_of(GPDF_Doc * doc, const GPDF_SignOptions * o,
    bool certified, GPDF_Ref * ref, GPDF_Rect * rect, bool * made) {
  char numbered[32];
  const char * name = o->field;
  size_t index = SIZE_MAX;
  GPDF_Field field;
  GPDF_Result result = GPDF_OK;

  for (unsigned n = 1; !name; n++) {
    (void)snprintf(numbered, sizeof numbered, "Signature%u", n);
    result = gpdf_doc_field_find(doc, numbered, &index);
    if (result != GPDF_OK) {
      return result;
    }
    if (index == SIZE_MAX) {
      name = numbered;
    }
  }
  result = gpdf_doc_field_find(doc, name, &index);
  /* Signing is permitted after a certification; adding a field is not. */
  if (result == GPDF_OK && index == SIZE_MAX && certified) {
    return GPDF_ERR_UNSUPPORTED;
  }
  if (result == GPDF_OK && index == SIZE_MAX) {
    const GPDF_NewWidget widget = {o->page, o->rect, NULL};
    GPDF_NewField spec;
    memset(&spec, 0, sizeof spec);
    spec.name = name;
    spec.type = GPDF_FIELD_SIGNATURE;
    spec.widgets = &widget;
    spec.widget_count = 1;
    result = gpdf_doc_field_add(doc, &spec, &index);
    *made = result == GPDF_OK;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_field(doc, index, &field);
  }
  const GPDF_Object * value = NULL;
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(doc, field.dictionary, "V", &value);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (field.type != GPDF_FIELD_SIGNATURE || !field.ref.number ||
      (value && gpdf_object_type(value) != GPDF_OBJECT_NULL)) {
    return GPDF_ERR_INVALID;
  }
  *ref = field.ref;
  memset(rect, 0, sizeof *rect);
  /* A widget of its own, or the field is its widget. */
  const GPDF_Object * widget = field.dictionary;
  if (field.widget_count && field.widgets[0].ref.number) {
    result = gpdf_doc_resolve(doc, field.widgets[0].ref, &widget);
  }
  return result == GPDF_OK ? rectangle(doc, widget, rect) : result;
}

/* One line of UTF-8 as a WinAnsiEncoding literal string. */
static bool show_line(const char * line, char * out, size_t * length) {
  const uint8_t * at = (const uint8_t *)line;
  size_t n = *length;
  out[n++] = '(';
  while (*at) {
    unsigned code = *at++;
    if (code >= 0x80) {
      /* Only Latin-1's own, which WinAnsi shares. */
      if ((code != 0xC2 && code != 0xC3) || (*at & 0xC0) != 0x80) {
        return false;
      }
      code = ((code & 0x1F) << 6) | (*at++ & 0x3F);
      if (code < 0xA0) {
        return false;
      }
    }
    if (code < 0x20 || code == '(' || code == ')' || code == '\\') {
      n += (size_t)snprintf(out + n, 5, "\\%03o", code);
    }
    else {
      out[n++] = (char)code;
    }
  }
  memcpy(out + n, ")'\n", 3);
  *length = n + 3;
  return true;
}

/* The widget's appearance: the lines, from the top. */
static GPDF_Result appearance(Made * m, const GPDF_SignOptions * o,
    double width, double height, GPDF_Ref * out) {
  const GPDF_Allocator * a = m->doc->allocator;
  size_t room = 128;
  for (size_t i = 0; i < o->line_count; i++) {
    if (!o->lines[i]) {
      return GPDF_ERR_INVALID;
    }
    room += 4 * strlen(o->lines[i]) + 8;
  }
  /* As large as the lines fit, to 12 points; nothing is broken or shrunk for
   * its width, which the box clips. */
  double size = height / (1.2 * (double)o->line_count + 0.4);
  size = size > 12 ? 12 : size;
  long long s = (long long)(size * 1000);
  long long top = (long long)((height - 0.2 * size) * 1000);
  char * content = a->malloc_fn(a->ctx, room);
  if (!content) {
    return GPDF_ERR_OOM;
  }
  /* In thousandths, so that no locale writes a comma. */
  size_t length = (size_t)snprintf(content, room,
      "BT /F %lld.%03lld Tf %lld.%03lld TL 2 %lld.%03lld Td\n", s / 1000,
      s % 1000, s * 6 / 5000, (s * 6 / 5) % 1000, top / 1000, top % 1000);
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && i < o->line_count; i++) {
    if (!show_line(o->lines[i], content, &length)) {
      result = GPDF_ERR_UNSUPPORTED;
    }
  }
  if (result == GPDF_OK) {
    memcpy(content + length, "ET", 2);
    length += 2;
  }

  const GPDF_Object * box[4] = {NULL, NULL, NULL, NULL};
  const GPDF_Object * made = NULL;
  const GPDF_Object * stream = NULL;
  GPDF_Ref font = {0, 0};
  entry(m, "Type", a_name(m, "Font"));
  entry(m, "Subtype", a_name(m, "Type1"));
  entry(m, "BaseFont", a_name(m, "Helvetica"));
  entry(m, "Encoding", a_name(m, "WinAnsiEncoding"));
  made = a_dictionary(m);
  if (result == GPDF_OK) {
    result = m->result;
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(m->doc, made, &font);
  }
  for (int i = 0; result == GPDF_OK && i < 4; i++) {
    result = gpdf_object_new_real(
        m->arena, i == 2 ? width : i == 3 ? height : 0, &box[i]);
  }
  if (result == GPDF_OK) {
    entry(m, "F", a_reference(m, font));
    made = a_dictionary(m);
    entry(m, "Font", made);
    const GPDF_Object * resources = a_dictionary(m);
    entry(m, "Type", a_name(m, "XObject"));
    entry(m, "Subtype", a_name(m, "Form"));
    entry(m, "BBox", an_array(m, box, 4));
    entry(m, "Resources", resources);
    made = a_dictionary(m);
    result = m->result;
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_stream(m->arena, made, content, length, &stream);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_add(m->doc, stream, out);
  }
  a->free_fn(a->ctx, content);
  return result;
}

static const GPDF_Object * a_date(Made * m, int64_t time) {
  GCHRON_Date day;
  gpdf_Date date;
  char text[GPDF_DATE_BYTES];
  const GPDF_Object * made = NULL;
  const int64_t days = (time >= 0 ? time : time - 86399) / 86400;
  const int64_t seconds = time - days * 86400;
  if (m->result != GPDF_OK) {
    return NULL;
  }
  if (gchron_calendar_from_epoch_day(NULL, days, &day) != GCHRON_OK ||
      day.year < 0 || day.year > 9999) {
    m->result = GPDF_ERR_INVALID;
    return NULL;
  }
  memset(&date, 0, sizeof date);
  date.value[0] = day.year;
  date.value[1] = day.month;
  date.value[2] = day.day;
  date.value[3] = (int)(seconds / 3600);
  date.value[4] = (int)(seconds / 60 % 60);
  date.value[5] = (int)(seconds % 60);
  date.parts = 6;
  date.zoned = true;
  gpdf_date_to_pdf(&date, text);
  m->result = gpdf_object_new_string(m->arena, text, strlen(text), &made);
  return made;
}

/* Add to the document everything the signed update holds. */
static GPDF_Result add_signature(GPDF_Doc * doc, GPDF_Arena * arena,
    const GPDF_SignOptions * o, size_t reserve, GPDF_Ref * out) {
  static const char * const FLAGS[] = {"SigFlags"};
  static const char * const PERMS[] = {"Perms"};
  Made m = {doc, arena, {0}, {0}, 0, GPDF_OK};
  const GPDF_Object * range[4];
  const GPDF_Object * contents = NULL;
  const GPDF_Object * reference = NULL;
  const GPDF_Object * made = NULL;
  const GPDF_Object * catalog = NULL;
  GPDF_Ref field = {0, 0};
  GPDF_Ref signature = {0, 0};
  GPDF_Rect rect;

  bool certified = false;
  bool new_field = false;
  m.result = check_signed(doc, o, &certified);
  if (m.result == GPDF_OK) {
    m.result = field_of(doc, o, certified, &field, &rect, &new_field);
  }
  range[0] = an_integer(&m, 0);
  for (int i = 1; i < 4; i++) {
    range[i] = an_integer(&m, UNKNOWN);
  }
  if (m.result == GPDF_OK) {
    uint8_t * zeros = gpdf_arena_alloc(arena, reserve);
    if (!zeros) {
      return GPDF_ERR_OOM;
    }
    memset(zeros, 0, reserve);
    m.result = gpdf_object_new_string(arena, zeros, reserve, &contents);
  }
  if (o->certify) {
    entry(&m, "Type", a_name(&m, "TransformParams"));
    entry(&m, "P", an_integer(&m, o->certify));
    entry(&m, "V", a_name(&m, "1.2"));
    made = a_dictionary(&m);
    entry(&m, "Type", a_name(&m, "SigRef"));
    entry(&m, "TransformMethod", a_name(&m, "DocMDP"));
    entry(&m, "TransformParams", made);
    made = a_dictionary(&m);
    reference = an_array(&m, &made, 1);
  }
  const bool stamp = o->format == GPDF_SIGNATURE_TIMESTAMP;
  entry(&m, "Type", a_name(&m, stamp ? "DocTimeStamp" : "Sig"));
  entry(&m, "Filter", a_name(&m, "Adobe.PPKLite"));
  entry(&m, "SubFilter",
      a_name(&m,
          stamp ? "ETSI.RFC3161"
              : o->format == GPDF_SIGNATURE_PKCS7_DETACHED
              ? "adbe.pkcs7.detached"
              : "ETSI.CAdES.detached"));
  /* These two come first, and are found by their names. */
  entry(&m, "ByteRange", an_array(&m, range, 4));
  entry(&m, "Contents", contents);
  text_entry(&m, "Name", o->name);
  text_entry(&m, "Reason", o->reason);
  text_entry(&m, "Location", o->location);
  text_entry(&m, "ContactInfo", o->contact);
  if (o->has_time) {
    entry(&m, "M", a_date(&m, o->time));
  }
  if (o->certify) {
    entry(&m, "Reference", reference);
  }
  made = a_dictionary(&m);
  if (m.result == GPDF_OK) {
    m.result = gpdf_doc_add(doc, made, &signature);
  }
  change(&m, field, "V", a_reference(&m, signature));

  /* The widget, which may be the field itself: drawn where it has a size and
   * there is something to draw, and printed and locked where it was made here.
   * Another's keeps its flags: changing them is no part of signing it. */
  if (m.result == GPDF_OK) {
    size_t index = SIZE_MAX;
    size_t count = 0;
    GPDF_Field f;
    GPDF_Ref widget = field;
    m.result = gpdf_doc_field_count(doc, &count);
    for (size_t i = 0; m.result == GPDF_OK && i < count; i++) {
      m.result = gpdf_doc_field(doc, i, &f);
      if (m.result == GPDF_OK && f.ref.number == field.number) {
        index = i;
        if (f.widget_count && f.widgets[0].ref.number) {
          widget = f.widgets[0].ref;
        }
        break;
      }
    }
    const double width = rect.right - rect.left;
    const double height = rect.top - rect.bottom;
    if (index != SIZE_MAX && width > 0 && height > 0 && o->line_count) {
      GPDF_Ref form = {0, 0};
      if (m.result == GPDF_OK) {
        m.result = appearance(&m, o, width, height, &form);
      }
      entry(&m, "N", a_reference(&m, form));
      made = a_dictionary(&m);
      change(&m, widget, "AP", made);
    }
    if (new_field) {
      change(&m, widget, "F", an_integer(&m, 132));
    }
  }

  made = an_integer(&m, 3);
  if (m.result == GPDF_OK) {
    m.result = gpdf_doc_form_change(doc, arena, FLAGS, &made, 1);
  }
  if (o->certify) {
    entry(&m, "DocMDP", a_reference(&m, signature));
    if (m.result == GPDF_OK) {
      m.result = gpdf_doc_catalog(doc, &catalog);
    }
    made = a_dictionary(&m);
    if (m.result == GPDF_OK) {
      m.result = gpdf_doc_edit_catalog(doc, arena, PERMS, &made, 1);
    }
  }
  *out = signature;
  return m.result;
}

/* ---- Evidence ------------------------------------------------------------ */

#define MOST_EVIDENCE 4096

static bool is_what_it_says(const GPDF_Evidence * item) {
  GCERT_X509 certificate;
  GCERT_Crl crl;
  GCERT_Ocsp ocsp;
  if (!item->der || !item->length) {
    return false;
  }
  switch (item->kind) {
  case GPDF_EVIDENCE_CERTIFICATE:
    return gcert_x509_parse(item->der, item->length, &certificate) ==
        GCERT_OK;
  case GPDF_EVIDENCE_CRL:
    return gcert_crl_parse(item->der, item->length, NULL, &crl) == GCERT_OK;
  case GPDF_EVIDENCE_OCSP:
    return gcert_ocsp_parse(item->der, item->length, &ocsp) == GCERT_OK;
  default:
    return false;
  }
}

/* Whether one of the streams `items` refer to decodes to these bytes. */
static GPDF_Result held(GPDF_Doc * doc, const GPDF_Object * const * items,
    size_t count, const GPDF_Evidence * item, bool * out) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && !*out && i < count; i++) {
    const GPDF_Object * stream = items[i];
    GPDF_Ref ref;
    if (gpdf_object_reference(stream, &ref) == GPDF_OK) {
      result = gpdf_doc_resolve(doc, ref, &stream);
    }
    if (result != GPDF_OK ||
        gpdf_object_type(stream) != GPDF_OBJECT_STREAM) {
      continue;
    }
    GPDF_Decoded decoded;
    const GPDF_Result read = gpdf_doc_stream_decode(doc, stream, &decoded);
    if (read == GPDF_OK) {
      *out = decoded.length == item->length &&
          !memcmp(decoded.data, item->der, item->length);
      gpdf_decoded_clear(&decoded, doc->allocator);
    } else if (read == GPDF_ERR_OOM || read == GPDF_ERR_LIMIT) {
      result = read;
    }
  }
  return result;
}

/* The `/DSS` array of one kind with what is new of it added.  `items` has room
 * for MOST_EVIDENCE, and `*added` counts what this wrote. */
static void evidence_array(Made * m, const GPDF_Object * dss,
    const char * key, GPDF_EvidenceKind kind, const GPDF_Evidence * evidence,
    size_t count, const GPDF_Object ** items, size_t * added) {
  const GPDF_Object * array = NULL;
  size_t n = 0;
  if (m->result == GPDF_OK) {
    m->result = gpdf_doc_entry_of(m->doc, dss, key, &array);
  }
  if (m->result == GPDF_OK && gpdf_array_count(array) > MOST_EVIDENCE) {
    m->result = GPDF_ERR_LIMIT;
  }
  for (; m->result == GPDF_OK && n < gpdf_array_count(array); n++) {
    items[n] = gpdf_array_get(array, n);
  }
  for (size_t i = 0; m->result == GPDF_OK && i < count; i++) {
    bool there = false;
    const GPDF_Object * stream = NULL;
    GPDF_Ref ref = {0, 0};
    if (evidence[i].kind != kind) {
      continue;
    }
    m->result = held(m->doc, items, n, &evidence[i], &there);
    if (m->result != GPDF_OK || there) {
      continue;
    }
    if (n == MOST_EVIDENCE) {
      m->result = GPDF_ERR_LIMIT;
      break;
    }
    const GPDF_Object * nothing = a_dictionary(m);
    if (m->result == GPDF_OK) {
      m->result = gpdf_object_new_stream(
          m->arena, nothing, evidence[i].der, evidence[i].length, &stream);
    }
    if (m->result == GPDF_OK) {
      m->result = gpdf_doc_add(m->doc, stream, &ref);
    }
    items[n++] = a_reference(m, ref);
    (*added)++;
  }
  if (n) {
    entry(m, key, an_array(m, items, n));
  }
}

GPDF_Result gpdf_doc_add_evidence(
    GPDF_Doc * doc, const GPDF_Evidence * evidence, size_t count) {
  static const char * const KINDS[] = {"Certs", "CRLs", "OCSPs"};
  static const char * const DSS[] = {"DSS"};
  if (!doc || (count && !evidence)) {
    return GPDF_ERR_INVALID;
  }
  if (count > MOST_EVIDENCE) {
    return GPDF_ERR_LIMIT;
  }
  for (size_t i = 0; i < count; i++) {
    if (!is_what_it_says(&evidence[i])) {
      return GPDF_ERR_INVALID;
    }
  }
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * dss = NULL;
  const GPDF_Object * arrays[3] = {NULL, NULL, NULL};
  size_t added = 0;
  Made m = {doc, NULL, {0}, {0}, 0, GPDF_OK};
  const GPDF_Object ** items = doc->allocator->malloc_fn(
      doc->allocator->ctx, 3 * MOST_EVIDENCE * sizeof *items);
  if (!items) {
    return GPDF_ERR_OOM;
  }
  m.result = gpdf_arena_create(doc->allocator, &m.arena);
  if (m.result == GPDF_OK) {
    m.result = gpdf_doc_catalog(doc, &catalog);
  }
  if (m.result == GPDF_OK) {
    m.result = gpdf_doc_entry_of(doc, catalog, "DSS", &dss);
  }
  /* Each array is made, and its entry held, before the dictionary is. */
  for (int k = 0; k < 3; k++) {
    evidence_array(&m, dss, KINDS[k], (GPDF_EvidenceKind)k, evidence, count,
        items + k * MOST_EVIDENCE, &added);
    arrays[k] = NULL;
    if (m.count) {
      arrays[k] = m.values[0];
      m.count = 0;
    }
  }
  if (m.result == GPDF_OK && added) {
    const char * keys[3];
    const GPDF_Object * values[3];
    size_t n = 0;
    const GPDF_Object * made = NULL;
    GPDF_Ref ref = {0, 0};
    for (int k = 0; k < 3; k++) {
      if (arrays[k]) {
        keys[n] = KINDS[k];
        values[n++] = arrays[k];
      }
    }
    m.result = gpdf_dictionary_with(doc, m.arena,
        gpdf_object_type(dss) == GPDF_OBJECT_DICTIONARY ? dss
                                                        : a_dictionary(&m),
        keys, values, n, &made);
    /* An indirect `/DSS` stays where it is. */
    const GPDF_Object * named = gpdf_dictionary_find(catalog, "DSS");
    if (m.result == GPDF_OK &&
        gpdf_object_reference(named, &ref) == GPDF_OK &&
        gpdf_object_type(dss) == GPDF_OBJECT_DICTIONARY) {
      m.result = gpdf_doc_set(doc, ref, made);
    } else if (m.result == GPDF_OK) {
      m.result = gpdf_doc_add(doc, made, &ref);
      made = a_reference(&m, ref);
      if (m.result == GPDF_OK) {
        m.result = gpdf_doc_edit_catalog(doc, m.arena, DSS, &made, 1);
      }
    }
  }
  gpdf_arena_destroy(m.arena);
  doc->allocator->free_fn(doc->allocator->ctx, items);
  return m.result;
}

/* ---- The bytes ----------------------------------------------------------- */

/* Where `text` first is at or after `from`, or `length`. */
static size_t find(const uint8_t * bytes, size_t length, size_t from,
    const char * text) {
  const size_t n = strlen(text);
  for (size_t i = from; i + n <= length; i++) {
    if (!memcmp(bytes + i, text, n)) {
      return i;
    }
  }
  return length;
}

/* Find the signature's object in the appended update, write `/ByteRange` over
 * what stood for it, and say where `/Contents` is. */
static GPDF_Result place_ranges(uint8_t * file, size_t length, size_t from,
    GPDF_Ref signature, size_t reserve, size_t * contents) {
  char opening[48];
  (void)snprintf(opening, sizeof opening, "\n%lu %u obj\n",
      (unsigned long)signature.number, (unsigned)signature.generation);
  /* The update may start without a line ending of its own. */
  from = find(file, length, from ? from - 1 : 0, opening);
  const size_t range = find(file, length, from, "/ByteRange");
  const size_t open = find(file, length, range, "[");
  const size_t close = find(file, length, open, "]");
  const size_t key = find(file, length, close, "/Contents");
  const size_t start = find(file, length, key, "<");
  if (start >= length || length - start < 2 * reserve + 2 ||
      file[start + 1] != '0' || file[start + 2 * reserve + 1] != '>') {
    return GPDF_ERR_INTERNAL;
  }
  const size_t end = start + 2 * reserve + 2;
  char numbers[96];
  const int n = snprintf(numbers, sizeof numbers, "0 %zu %zu %zu", start, end,
      length - end);
  if (n < 0 || (size_t)n > close - open - 1) {
    return GPDF_ERR_LIMIT;
  }
  memset(file + open + 1, ' ', close - open - 1);
  memcpy(file + open + 1, numbers, (size_t)n);
  *contents = start;
  return GPDF_OK;
}

static GPDF_Result from_cms(GCERT_Result made) {
  switch (made) {
  case GCERT_OK:
    return GPDF_OK;
  case GCERT_ERR_OOM:
    return GPDF_ERR_OOM;
  case GCERT_ERR_UNSUPPORTED:
    return GPDF_ERR_UNSUPPORTED;
  case GCERT_ERR_MISMATCH:
    return GPDF_ERR_MISMATCH;
  case GCERT_ERR_LIMIT:
    return GPDF_ERR_LIMIT;
  default:
    return GPDF_ERR_INVALID;
  }
}

/* The message's content and signer, the same in either step.  `*covered` is
 * the file without `/Contents`, to be freed. */
static GPDF_Result message_of(const GPDF_Allocator * a,
    const GPDF_SignOptions * o, const uint8_t * file, size_t length,
    size_t contents, size_t contents_length, uint8_t ** covered,
    GCERT_CmsNewContent * content, GCERT_CmsNewSigner * signer) {
  const size_t end = contents + contents_length;
  uint8_t * joined = a->malloc_fn(a->ctx, length - contents_length + 1);
  if (!joined) {
    return GPDF_ERR_OOM;
  }
  memcpy(joined, file, contents);
  memcpy(joined + contents, file + end, length - end);
  memset(content, 0, sizeof *content);
  content->data = joined;
  content->data_len = length - contents_length;
  content->detached = 1;
  memset(signer, 0, sizeof *signer);
  signer->certificate = o->certificate;
  signer->certificate_len = o->certificate_len;
  signer->hash = o->hash;
  signer->flags = o->pss ? GCERT_CMS_SIGN_PSS : 0;
  /* PAdES records the time in `/M` and forbids the attribute. */
  if (o->format == GPDF_SIGNATURE_PKCS7_DETACHED && o->has_time) {
    signer->has_signing_time = 1;
    signer->signing_time = o->time;
  }
  *covered = joined;
  return GPDF_OK;
}

/* A time-stamp over `data` from the caller's authority, checked against what
 * was asked.  `*response` holds the answer `*token` points into, to be freed. */
static GPDF_Result time_stamp(const GPDF_Allocator * a,
    const GPDF_SignOptions * o, const void * data, size_t length,
    size_t capacity, uint8_t ** response, const uint8_t ** token,
    size_t * token_length) {
  uint8_t digest[32];
  uint8_t nonce[16];
  uint8_t request[GCERT_TSP_REQUEST_MAX];
  size_t request_length = 0;
  GCERT_TspNewRequest ask;
  *response = NULL;
  if (gsec_sha256(data, length, digest) != GSEC_OK ||
      gsec_random_bytes(nonce, sizeof nonce, NULL) != GSEC_OK) {
    return GPDF_ERR_INTERNAL;
  }
  memset(&ask, 0, sizeof ask);
  ask.hash = GSEC_RSA_SHA256;
  ask.digest = digest;
  ask.digest_len = sizeof digest;
  ask.nonce = nonce;
  ask.nonce_len = sizeof nonce;
  ask.cert_req = 1;
  GPDF_Result result = from_cms(gcert_tsp_request_build(
      &ask, request, sizeof request, &request_length));
  if (result != GPDF_OK) {
    return result;
  }
  *response = a->malloc_fn(a->ctx, capacity ? capacity : 1);
  if (!*response) {
    return GPDF_ERR_OOM;
  }
  size_t answered = 0;
  result = o->timestamp(o->timestamp_context, request, request_length,
      *response, capacity, &answered);
  GCERT_TspResponse said;
  GCERT_TspToken * parsed = NULL;
  memset(&said, 0, sizeof said);
  if (result == GPDF_OK && answered > capacity) {
    result = GPDF_ERR_LIMIT;
  }
  if (result == GPDF_OK) {
    result = from_cms(gcert_tsp_response_parse(*response, answered, &said));
  }
  if (result == GPDF_OK && !said.token) {
    result = GPDF_ERR_MISMATCH;
  }
  if (result == GPDF_OK) {
    result = from_cms(gcert_tsp_token_parse(
        a, said.token, said.token_len, 0, NULL, &parsed));
  }
  if (result == GPDF_OK) {
    GCERT_TspVerifyInput input;
    GCERT_TspReport report;
    memset(&input, 0, sizeof input);
    input.request = request;
    input.request_len = request_length;
    result = from_cms(gcert_tsp_token_verify(parsed, &input, &report));
    if (result == GPDF_OK && report.problems) {
      result = GPDF_ERR_MISMATCH;
    }
  }
  gcert_tsp_token_free(parsed);
  if (result == GPDF_OK) {
    *token = said.token;
    *token_length = said.token_len;
  }
  return result;
}

/* The message with a time-stamp over its signature (RFC 3161 appendix A). */
static GPDF_Result stamped(const GPDF_Allocator * a,
    const GPDF_SignOptions * o, size_t capacity, unsigned char ** message,
    size_t * length) {
  /* id-aa-signatureTimeStampToken, 1.2.840.113549.1.9.16.2.14. */
  static const uint8_t TYPE[] = {
      0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x09, 0x10, 0x02, 0x0E};
  GCERT_Cms * cms = NULL;
  uint8_t * response = NULL;
  const uint8_t * token = NULL;
  size_t token_length = 0;
  GPDF_Result result =
      from_cms(gcert_cms_parse(a, *message, *length, 0, NULL, &cms));
  if (result == GPDF_OK) {
    const GCERT_CmsSigner * signer = &gcert_cms_signed_data(cms)->signers[0];
    result = time_stamp(a, o, signer->signature, signer->signature_len,
        capacity, &response, &token, &token_length);
  }
  gcert_cms_free(cms);
  if (result == GPDF_OK) {
    GCERT_CmsNewAttribute attribute;
    unsigned char * made = NULL;
    size_t made_length = 0;
    attribute.type = TYPE;
    attribute.type_len = sizeof TYPE;
    attribute.value = token;
    attribute.value_len = token_length;
    result = from_cms(gcert_cms_add_unsigned_attribute(
        a, *message, *length, 0, &attribute, NULL, &made, &made_length));
    if (result == GPDF_OK) {
      gcert_cms_encoding_free(a, *message);
      *message = made;
      *length = made_length;
    }
  }
  a->free_fn(a->ctx, response);
  return result;
}

/* Write `length` bytes in hexadecimal into the room for `/Contents`. */
static GPDF_Result put_contents(uint8_t * file, size_t contents,
    size_t contents_length, const uint8_t * bytes, size_t length) {
  static const char DIGITS[] = "0123456789ABCDEF";
  if (length > (contents_length - 2) / 2) {
    return GPDF_ERR_LIMIT;
  }
  for (size_t i = 0; i < length; i++) {
    file[contents + 1 + 2 * i] = (uint8_t)DIGITS[bytes[i] >> 4];
    file[contents + 2 + 2 * i] = (uint8_t)DIGITS[bytes[i] & 15];
  }
  return GPDF_OK;
}

/* A document time-stamp: the token is the message. */
static GPDF_Result fill_stamp(const GPDF_Allocator * a,
    const GPDF_SignOptions * o, uint8_t * file, size_t length,
    size_t contents, size_t contents_length) {
  const size_t end = contents + contents_length;
  uint8_t * joined = a->malloc_fn(a->ctx, length - contents_length + 1);
  if (!joined) {
    return GPDF_ERR_OOM;
  }
  memcpy(joined, file, contents);
  memcpy(joined + contents, file + end, length - end);
  uint8_t * response = NULL;
  const uint8_t * token = NULL;
  size_t token_length = 0;
  GPDF_Result result = time_stamp(a, o, joined, length - contents_length,
      contents_length / 2 + 1024, &response, &token, &token_length);
  if (result == GPDF_OK) {
    result = put_contents(
        file, contents, contents_length, token, token_length);
  }
  a->free_fn(a->ctx, response);
  a->free_fn(a->ctx, joined);
  return result;
}

/* Sign over the file and write the message, in hexadecimal, into its room. */
static GPDF_Result fill(const GPDF_Allocator * a, const GPDF_SignOptions * o,
    uint8_t * file, size_t length, size_t contents, size_t contents_length,
    const void * signature, size_t signature_length) {
  uint8_t * covered = NULL;
  GCERT_CmsNewSigner signer;
  GCERT_CmsNewMessage message;
  unsigned char * made = NULL;
  size_t made_length = 0;
  memset(&message, 0, sizeof message);
  GPDF_Result result = message_of(a, o, file, length, contents,
      contents_length, &covered, &message.content, &signer);
  if (result != GPDF_OK) {
    return result;
  }
  if (signature) {
    signer.signature = signature;
    signer.signature_len = signature_length;
  }
  else {
    signer.key = o->key;
    signer.sign = o->sign;
    signer.sign_context = o->sign_context;
  }
  message.signers = &signer;
  message.signer_count = 1;
  message.certificates = o->chain;
  message.certificate_count = o->chain_count;
  result = from_cms(gcert_cms_sign(a, &message, &made, &made_length));
  if (result == GPDF_OK && o->timestamp) {
    result = stamped(
        a, o, contents_length / 2 + 1024, &made, &made_length);
  }
  if (result == GPDF_OK) {
    result =
        put_contents(file, contents, contents_length, made, made_length);
  }
  gcert_cms_encoding_free(a, made);
  a->free_fn(a->ctx, covered);
  return result;
}

static bool usable(const GPDF_SignOptions * o) {
  if (o && o->format == GPDF_SIGNATURE_TIMESTAMP) {
    return o->timestamp && !o->certificate && !o->certificate_len &&
        !o->chain_count && !o->key && !o->sign && !o->hash && !o->pss &&
        !o->certify && !o->has_time && !o->name && !o->reason &&
        !o->location && !o->contact && (!o->line_count || o->lines) &&
        o->line_count <= 64 && o->reserve <= (size_t)1 << 24;
  }
  return o && o->certificate && o->certificate_len &&
      (o->format == GPDF_SIGNATURE_OTHER ||
          o->format == GPDF_SIGNATURE_CADES ||
          o->format == GPDF_SIGNATURE_PKCS7_DETACHED) &&
      o->certify >= 0 && o->certify <= 3 && (!o->line_count || o->lines) &&
      o->line_count <= 64 && (!o->chain_count || o->chain) &&
      o->reserve <= (size_t)1 << 24;
}

/* The file with its ranges written and nothing signed. */
static GPDF_Result unsigned_file(GPDF_Doc * doc, const GPDF_SignOptions * o,
    uint8_t ** file, size_t * length, size_t * contents,
    size_t * contents_length) {
  GPDF_Arena * arena = NULL;
  GPDF_Ref signature = {0, 0};
  GPDF_SaveOptions save;
  size_t reserve = o->reserve;

  if (!reserve) {
    reserve = 16384 + o->certificate_len;
    for (size_t i = 0; i < o->chain_count; i++) {
      reserve += o->chain[i].encoding_len;
    }
    /* A token carries its authority's certificates. */
    reserve += o->timestamp ? 16384 : 0;
  }
  const size_t original = (size_t)doc->source->size;
  GPDF_Result result = gpdf_arena_create(doc->allocator, &arena);
  if (result == GPDF_OK) {
    result = add_signature(doc, arena, o, reserve, &signature);
  }
  gpdf_arena_destroy(arena);
  if (result == GPDF_OK) {
    memset(&save, 0, sizeof save);
    save.mode = GPDF_SAVE_APPEND;
    result = gpdf_doc_save_to_memory(doc, &save, file, length);
  }
  if (result == GPDF_OK) {
    result = place_ranges(
        *file, *length, original, signature, reserve, contents);
    *contents_length = 2 * reserve + 2;
    if (result != GPDF_OK) {
      doc->allocator->free_fn(doc->allocator->ctx, *file);
      *file = NULL;
    }
  }
  return result;
}

GPDF_Result gpdf_doc_sign(GPDF_Doc * doc, const GPDF_SignOptions * options,
    uint8_t ** out, size_t * out_length) {
  size_t contents = 0;
  size_t contents_length = 0;
  if (!doc || !out || !out_length || !usable(options) ||
      (options->format != GPDF_SIGNATURE_TIMESTAMP &&
          !!options->key == !!options->sign)) {
    return GPDF_ERR_INVALID;
  }
  *out = NULL;
  *out_length = 0;
  GPDF_Result result = unsigned_file(
      doc, options, out, out_length, &contents, &contents_length);
  if (result == GPDF_OK) {
    result = options->format == GPDF_SIGNATURE_TIMESTAMP
        ? fill_stamp(doc->allocator, options, *out, *out_length, contents,
              contents_length)
        : fill(doc->allocator, options, *out, *out_length, contents,
              contents_length, NULL, 0);
    if (result != GPDF_OK) {
      doc->allocator->free_fn(doc->allocator->ctx, *out);
      *out = NULL;
      *out_length = 0;
    }
  }
  return result;
}

void gpdf_prepared_signature_clear(
    GPDF_Doc * doc, GPDF_PreparedSignature * prepared) {
  if (!doc || !prepared) {
    return;
  }
  doc->allocator->free_fn(doc->allocator->ctx, prepared->file);
  gcert_cms_encoding_free(doc->allocator, prepared->attributes);
  memset(prepared, 0, sizeof *prepared);
}

GPDF_Result gpdf_doc_sign_prepare(GPDF_Doc * doc,
    const GPDF_SignOptions * options, GPDF_PreparedSignature * out) {
  uint8_t * covered = NULL;
  GCERT_CmsNewContent content;
  GCERT_CmsNewSigner signer;
  if (!doc || !out || !usable(options) ||
      options->format == GPDF_SIGNATURE_TIMESTAMP) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  GPDF_Result result = unsigned_file(doc, options, &out->file, &out->length,
      &out->contents, &out->contents_length);
  if (result == GPDF_OK) {
    result = message_of(doc->allocator, options, out->file, out->length,
        out->contents, out->contents_length, &covered, &content, &signer);
  }
  if (result == GPDF_OK) {
    result = from_cms(gcert_cms_signed_attributes(doc->allocator, &content,
        &signer, &out->attributes, &out->attributes_length, out->digest,
        &out->digest_length));
  }
  doc->allocator->free_fn(doc->allocator->ctx, covered);
  if (result != GPDF_OK) {
    gpdf_prepared_signature_clear(doc, out);
  }
  return result;
}

GPDF_Result gpdf_sign_complete(const GPDF_Allocator * allocator,
    const GPDF_SignOptions * options, uint8_t * file, size_t length,
    size_t contents, size_t contents_length, const void * signature,
    size_t signature_length) {
  if (!usable(options) || options->format == GPDF_SIGNATURE_TIMESTAMP ||
      !file || !signature || !signature_length ||
      contents_length < 2 || contents > length ||
      contents_length > length - contents || file[contents] != '<' ||
      file[contents + contents_length - 1] != '>') {
    return GPDF_ERR_INVALID;
  }
  return fill(allocator ? allocator : gpdf_allocator_default(), options, file,
      length, contents, contents_length, signature, signature_length);
}
