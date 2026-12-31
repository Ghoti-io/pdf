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
 */

/**
 * @file
 *
 * The encryption dictionary (ISO 32000-1, 7.6.1 and 7.6.3), crypt filters
 * (7.6.5), and which of a document's strings and streams they cover.
 */

#include "secure.h"
#include "pubsec.h"

#include "../doc/doc.h"
#include "../doc/shared.h"
#include "../object/internal.h"

#include <ghoti.io/security/random.h>
#include <ghoti.io/security/secret.h>
#include <ghoti.io/unicode/saslprep.h>

#include <string.h>

/* How deep the dictionary is followed. */
#define DICTIONARY_DEPTH 8
/* Past this a SASLprep result is cut anyway. */
#define PREPARED_MAX 512

void gpdf_security_free(
    const GPDF_Allocator * allocator, gpdf_Security * security) {
  if (!security) {
    return;
  }
  allocator->free_fn(allocator->ctx, security->id);
  gsec_wipe(security, sizeof *security);
  allocator->free_fn(allocator->ctx, security);
}

bool gpdf_security_locked(const gpdf_Security * s) {
  return s &&
      (s->usable != GPDF_OK ||
          (!s->unlocked &&
              (s->streams != GPDF_CRYPT_NONE ||
                  s->strings != GPDF_CRYPT_NONE)));
}

static bool name_is(const GPDF_Object * object, const char * name) {
  return object && object->type == GPDF_OBJECT_NAME &&
      object->as.text.length == strlen(name) &&
      !memcmp(object->as.text.bytes, name, object->as.text.length);
}

/* ---- Reading the dictionary --------------------------------------------- */

/* A copy with every reference followed; NULL for one past the depth. */
static GPDF_Result flatten(GPDF_Doc * doc, const GPDF_Object * object,
    unsigned depth, const GPDF_Object ** out) {
  GPDF_Result result = gpdf_doc_get(doc, object, &object);
  const GPDF_Object ** parts = NULL;
  size_t count;
  size_t i;

  if (result != GPDF_OK) {
    return result;
  }
  if (depth > DICTIONARY_DEPTH) {
    return GPDF_ERR_CORRUPT;
  }
  /* Nothing of a security handler's dictionary is a stream. */
  if (object->type == GPDF_OBJECT_STREAM) {
    return GPDF_ERR_CORRUPT;
  }
  if (object->type != GPDF_OBJECT_ARRAY &&
      object->type != GPDF_OBJECT_DICTIONARY) {
    return gpdf_object_copy(doc->fixed, object, 1, out);
  }
  count = object->type == GPDF_OBJECT_ARRAY ? object->as.array.count
                                            : object->as.dictionary.count;
  if (count > 64) {
    return GPDF_ERR_CORRUPT;
  }
  parts = gpdf_arena_alloc(doc->fixed, (count * 2 + 1) * sizeof *parts);
  if (!parts) {
    return GPDF_ERR_OOM;
  }
  for (i = 0; result == GPDF_OK && i < count; i++) {
    if (object->type == GPDF_OBJECT_ARRAY) {
      result =
          flatten(doc, object->as.array.items[i], depth + 1, &parts[i]);
    } else {
      result = gpdf_object_copy(
          doc->fixed, object->as.dictionary.keys[i], 1, &parts[i]);
      if (result == GPDF_OK) {
        result = flatten(doc, object->as.dictionary.values[i], depth + 1,
            &parts[count + i]);
      }
    }
  }
  if (result != GPDF_OK) {
    return result;
  }
  return object->type == GPDF_OBJECT_ARRAY
      ? gpdf_object_new_array(doc->fixed, parts, count, out)
      : gpdf_object_new_dictionary(
            doc->fixed, parts, parts + count, count, out);
}

/* A string of at least `length` bytes, its first `length` copied. */
static bool take_string(const GPDF_Object * dictionary, const char * key,
    size_t length, uint8_t * out) {
  const GPDF_Object * value = gpdf_dictionary_find(dictionary, key);
  if (!value || value->type != GPDF_OBJECT_STRING ||
      value->as.text.length < length) {
    return false;
  }
  memcpy(out, value->as.text.bytes, length);
  return true;
}

static bool take_integer(
    const GPDF_Object * dictionary, const char * key, int64_t * out) {
  const GPDF_Object * value = gpdf_dictionary_find(dictionary, key);
  return value && gpdf_object_integer(value, out) == GPDF_OK;
}

/* The method of the crypt filter a name names; false for one not understood. */
static bool filter_method(const GPDF_Object * dictionary,
    const GPDF_Object * name, GPDF_CryptMethod * out) {
  const GPDF_Object * filters = gpdf_dictionary_find(dictionary, "CF");
  const GPDF_Object * filter;
  const GPDF_Object * method;

  *out = GPDF_CRYPT_NONE;
  if (!name || name_is(name, "Identity")) {
    return true;
  }
  if (name->type != GPDF_OBJECT_NAME || !filters) {
    return false;
  }
  filter = gpdf_dictionary_find_bytes(
      filters, name->as.text.bytes, name->as.text.length);
  if (!filter || filter->type != GPDF_OBJECT_DICTIONARY) {
    return false;
  }
  method = gpdf_dictionary_find(filter, "CFM");
  if (name_is(method, "V2")) {
    *out = GPDF_CRYPT_RC4;
  } else if (name_is(method, "AESV2")) {
    *out = GPDF_CRYPT_AES_128;
  } else if (name_is(method, "AESV3")) {
    *out = GPDF_CRYPT_AES_256;
  } else {
    return !method || name_is(method, "None");
  }
  return true;
}

/* Whether a method can take the key the dictionary's version makes. */
static bool fits(GPDF_CryptMethod method, unsigned version) {
  return method == GPDF_CRYPT_NONE ||
      (version == 5 ? method == GPDF_CRYPT_AES_256
                    : method != GPDF_CRYPT_AES_256);
}

/* Whether this is a string, or an array of one or more of them. */
static bool recipient_list(const GPDF_Object * list) {
  size_t i;
  if (!list) {
    return false;
  }
  if (list->type == GPDF_OBJECT_STRING) {
    return true;
  }
  if (list->type != GPDF_OBJECT_ARRAY || !list->as.array.count) {
    return false;
  }
  for (i = 0; i < list->as.array.count; i++) {
    if (list->as.array.items[i]->type != GPDF_OBJECT_STRING) {
      return false;
    }
  }
  return true;
}

/* A crypt filter's key length in bytes: in bits as this handler states it, or
 * in bytes as some writers do, and `otherwise` where it says nothing. */
static bool key_bytes(
    const GPDF_Object * holder, int64_t otherwise, size_t * out) {
  int64_t bits = otherwise;
  (void)take_integer(holder, "Length", &bits);
  if (bits >= 5 && bits <= 16) {
    bits *= 8;
  }
  if (bits < 40 || bits > 128 || bits % 8) {
    return false;
  }
  *out = (size_t)bits / 8;
  return true;
}

/*
 * The public-key handler's dictionary (ISO 32000-1, 7.6.4).  One key opens the
 * document, so the crypt filters that are not Identity have to be one.
 */
static bool understand_public_key(gpdf_Security * s) {
  const GPDF_Object * d = s->dictionary;
  const GPDF_Object * sub = gpdf_dictionary_find(d, "SubFilter");
  const GPDF_Object * metadata = gpdf_dictionary_find(d, "EncryptMetadata");
  static const char * const USES[3] = {"StmF", "StrF", "EFF"};
  GPDF_CryptMethod * const methods[3] = {
      &s->streams, &s->strings, &s->attachments};
  const GPDF_Object * filters;
  const GPDF_Object * used = NULL;
  const GPDF_Object * filter = NULL;
  int64_t v = 0;
  size_t i;

  s->public_key = true;
  if (!take_integer(d, "V", &v)) {
    return false;
  }
  s->secrets.version = (unsigned)v;
  if (name_is(sub, "adbe.pkcs7.s3") || name_is(sub, "adbe.pkcs7.s4")) {
    if (v != 1 && v != 2) {
      return false;
    }
    s->recipients = gpdf_dictionary_find(d, "Recipients");
    if (v == 1) {
      s->secrets.key_length = 5;
    } else if (!key_bytes(d, 40, &s->secrets.key_length)) {
      return false;
    }
    s->streams = s->strings = s->attachments = GPDF_CRYPT_RC4;
  } else if (name_is(sub, "adbe.pkcs7.s5")) {
    if (v != 4 && v != 5) {
      return false;
    }
    filters = gpdf_dictionary_find(d, "CF");
    for (i = 0; i < 3; i++) {
      const GPDF_Object * name = gpdf_dictionary_find(d, USES[i]);
      if (i == 2 && !name) {
        *methods[2] = s->streams;
        break;
      }
      if (!filter_method(d, name, methods[i])) {
        return false;
      }
      if (!name || name_is(name, "Identity")) {
        continue;
      }
      if (used &&
          (used->as.text.length != name->as.text.length ||
              memcmp(used->as.text.bytes, name->as.text.bytes,
                  name->as.text.length))) {
        return false;
      }
      used = name;
    }
    if (!used || !filters) {
      return false;
    }
    filter = gpdf_dictionary_find_bytes(
        filters, used->as.text.bytes, used->as.text.length);
    /* filter_method() has found it a dictionary. */
    s->recipients = gpdf_dictionary_find(filter, "Recipients");
    if (name_is(gpdf_dictionary_find(filter, "CFM"), "AESV3")) {
      s->secrets.key_length = 32;
    } else if (name_is(gpdf_dictionary_find(filter, "CFM"), "AESV2")) {
      s->secrets.key_length = 16;
    } else if (!key_bytes(filter, 128, &s->secrets.key_length)) {
      return false;
    }
    if (gpdf_dictionary_find(filter, "EncryptMetadata")) {
      metadata = gpdf_dictionary_find(filter, "EncryptMetadata");
    }
  } else {
    return false;
  }
  s->secrets.encrypt_metadata = true;
  if (v >= 4 && metadata && metadata->type == GPDF_OBJECT_BOOLEAN) {
    s->secrets.encrypt_metadata = metadata->as.boolean;
  }
  return recipient_list(s->recipients) &&
      fits(s->streams, s->secrets.version) &&
      fits(s->strings, s->secrets.version) &&
      fits(s->attachments, s->secrets.version);
}

/* Fill a handler from its dictionary; false for one not understood. */
static bool understand(gpdf_Security * s) {
  const GPDF_Object * d = s->dictionary;
  int64_t v = 0;
  int64_t r = 0;
  int64_t p = 0;
  int64_t bits = 40;
  const GPDF_Object * metadata;

  if (!d || d->type != GPDF_OBJECT_DICTIONARY) {
    return false;
  }
  if (name_is(gpdf_dictionary_find(d, "Filter"), "Adobe.PubSec")) {
    return understand_public_key(s);
  }
  if (!name_is(gpdf_dictionary_find(d, "Filter"), "Standard") ||
      !take_integer(d, "V", &v) || !take_integer(d, "R", &r) ||
      !take_integer(d, "P", &p)) {
    return false;
  }
  if (!((v == 1 && (r == 2 || r == 3)) || (v == 2 && r == 3) ||
          (v == 4 && r == 4) || (v == 5 && (r == 5 || r == 6)))) {
    return false;
  }
  s->secrets.version = (unsigned)v;
  s->secrets.revision = (unsigned)r;
  s->secrets.p = (uint32_t)(uint64_t)p;
  metadata = gpdf_dictionary_find(d, "EncryptMetadata");
  s->secrets.encrypt_metadata = true;
  if (v >= 4 && metadata && metadata->type == GPDF_OBJECT_BOOLEAN) {
    s->secrets.encrypt_metadata = metadata->as.boolean;
  }
  if (v == 2) {
    (void)take_integer(d, "Length", &bits);
    if (bits >= 5 && bits <= 16) {
      bits *= 8; /* Given in bytes, as some writers do. */
    }
    if (bits < 40 || bits > 128 || bits % 8) {
      return false;
    }
  } else {
    bits = v == 1 ? 40 : v == 4 ? 128 : 256;
  }
  s->secrets.key_length = (size_t)bits / 8;
  if (v == 5) {
    if (!take_string(d, "O", 48, s->secrets.o) ||
        !take_string(d, "U", 48, s->secrets.u) ||
        !take_string(d, "OE", 32, s->secrets.oe) ||
        !take_string(d, "UE", 32, s->secrets.ue) ||
        (r == 6 && !take_string(d, "Perms", 16, s->secrets.perms))) {
      return false;
    }
  } else if (!take_string(d, "O", 32, s->secrets.o) ||
      !take_string(d, "U", 32, s->secrets.u)) {
    return false;
  }
  if (v < 4) {
    s->streams = s->strings = s->attachments = GPDF_CRYPT_RC4;
    return true;
  }
  if (!filter_method(d, gpdf_dictionary_find(d, "StmF"), &s->streams) ||
      !filter_method(d, gpdf_dictionary_find(d, "StrF"), &s->strings)) {
    return false;
  }
  s->attachments = s->streams;
  if (gpdf_dictionary_find(d, "EFF") &&
      !filter_method(d, gpdf_dictionary_find(d, "EFF"), &s->attachments)) {
    return false;
  }
  return fits(s->streams, s->secrets.version) &&
      fits(s->strings, s->secrets.version) &&
      fits(s->attachments, s->secrets.version);
}

/* What does not stop the whole load leaves the handler not usable. */
static bool fatal(GPDF_Result result) {
  return result == GPDF_ERR_OOM || result == GPDF_ERR_IO ||
      result == GPDF_ERR_LIMIT;
}

GPDF_Result gpdf_security_read(GPDF_Doc * doc, const GPDF_Object * value,
    const GPDF_Object * id) {
  const GPDF_Allocator * a = doc->allocator;
  gpdf_Security * s = a->calloc_fn(a->ctx, 1, sizeof *s);
  const GPDF_Object * first = NULL;
  GPDF_Result result;

  if (!s) {
    return GPDF_ERR_OOM;
  }
  if (value && value->type == GPDF_OBJECT_REFERENCE) {
    s->number = value->as.ref.number;
  }
  result = value ? flatten(doc, value, 0, &s->dictionary) : GPDF_ERR_CORRUPT;
  if (fatal(result)) {
    gpdf_security_free(a, s);
    return result;
  }
  if (result != GPDF_OK) {
    s->dictionary = NULL;
  }
  if (id) {
    result = gpdf_doc_get(doc, id, &id);
    if (result == GPDF_OK && gpdf_array_get(id, 0)) {
      result = gpdf_doc_get(doc, gpdf_array_get(id, 0), &first);
    }
    if (fatal(result)) {
      gpdf_security_free(a, s);
      return result;
    }
    if (result == GPDF_OK && first && first->type == GPDF_OBJECT_STRING &&
        first->as.text.length) {
      s->id = a->malloc_fn(a->ctx, first->as.text.length);
      if (!s->id) {
        gpdf_security_free(a, s);
        return GPDF_ERR_OOM;
      }
      memcpy(s->id, first->as.text.bytes, first->as.text.length);
      s->secrets.id = s->id;
      s->secrets.id_length = first->as.text.length;
    }
  }
  if (!understand(s)) {
    s->usable = GPDF_ERR_UNSUPPORTED;
    s->dictionary = NULL;
    s->recipients = NULL;
    s->streams = s->strings = s->attachments = GPDF_CRYPT_NONE;
    gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_SECURITY_HANDLER, 0);
  }
  /* Following a reference out of the dictionary can set off a repair, which
   * reads the handler for itself.  That one stands: it may have decrypted
   * object streams already. */
  if (doc->security) {
    gpdf_security_free(a, s);
    return GPDF_OK;
  }
  doc->security = s;
  return GPDF_OK;
}

/* ---- Passwords ---------------------------------------------------------- */

static GPDF_Result attempt(
    GPDF_Doc * doc, const uint8_t * password, size_t length) {
  gpdf_Security * s = doc->security;
  uint8_t key[32] = {0};
  bool owner = false;
  GPDF_Result result = gpdf_crypt_authenticate(
      doc->allocator, &s->secrets, password, length, key, &owner);

  if (result == GPDF_OK) {
    memcpy(s->key, key, sizeof key);
    s->unlocked = true;
    s->owner = owner;
    if (s->secrets.revision == 6 &&
        !gpdf_crypt_perms_agree(&s->secrets, key)) {
      gpdf_diagnostics_add(doc->diagnostics, GPDF_DIAG_PERMISSIONS, 0);
    }
  }
  gsec_wipe(key, sizeof key);
  return result;
}

GPDF_Result gpdf_security_try(
    GPDF_Doc * doc, const char * password, size_t length) {
  const gpdf_Security * s = doc->security;
  const uint8_t * bytes = (const uint8_t *)(password ? password : "");
  uint8_t prepared[PREPARED_MAX];
  size_t made = 0;
  bool other = false;
  GPDF_Result result;

  if (s->usable != GPDF_OK) {
    return s->usable;
  }
  if (s->secrets.revision >= 5) {
    /* Revisions 5 and 6 take SASLprep's form, and writers that skipped it the
     * bytes as they were. */
    other = guni_saslprep((const char *)bytes, length,
                GUNI_SASLPREP_ALLOW_UNASSIGNED, NULL, (char *)prepared,
                sizeof prepared, &made) == GUNI_OK;
  } else {
    /* The earlier ones take PDFDocEncoding, which the bytes given may be. */
    other = length <= sizeof prepared &&
        gpdf_text_to_pdfdoc(bytes, length, prepared, &made);
  }
  other = other && (made != length || memcmp(prepared, bytes, length));
  result = attempt(doc, other ? prepared : bytes, other ? made : length);
  if (result == GPDF_ERR_MISMATCH && other) {
    result = attempt(doc, bytes, length);
  }
  gsec_wipe(prepared, sizeof prepared);
  return result;
}

/* ---- Recipients --------------------------------------------------------- */

GPDF_Result gpdf_security_try_credential(
    GPDF_Doc * doc, const GPDF_Credential * credential) {
  gpdf_Security * s = doc->security;
  const GPDF_Object * const * items = &s->recipients;
  size_t count = 1;
  uint8_t plain[GPDF_PUBSEC_PLAIN];
  bool weak = false;
  bool unsupported = false;
  GPDF_Result result = GPDF_ERR_MISMATCH;
  size_t i;

  if (s->usable != GPDF_OK) {
    return s->usable;
  }
  if (s->recipients->type == GPDF_OBJECT_ARRAY) {
    items = s->recipients->as.array.items;
    count = s->recipients->as.array.count;
  }
  /* The first message that opens, as ISO 32000-1 has it for a recipient named
   * in several. */
  for (i = 0; result != GPDF_OK && i < count; i++) {
    result = gpdf_pubsec_open(doc->allocator, items[i]->as.text.bytes,
        items[i]->as.text.length, credential, plain, &weak);
    if (result == GPDF_ERR_UNSUPPORTED) {
      unsupported = true;
    } else if (result != GPDF_OK && result != GPDF_ERR_MISMATCH) {
      break;
    }
  }
  if (result == GPDF_ERR_UNSUPPORTED) {
    result = GPDF_ERR_MISMATCH;
  }
  if (result == GPDF_ERR_MISMATCH && unsupported) {
    result = GPDF_ERR_UNSUPPORTED;
  }
  if (result == GPDF_OK) {
    result = gpdf_pubsec_key(s->secrets.version, s->secrets.key_length,
        s->secrets.encrypt_metadata, plain, items, count, s->key);
  }
  if (result == GPDF_OK) {
    /* The permissions follow the seed, most significant byte first. */
    s->secrets.p = (uint32_t)plain[20] << 24 | (uint32_t)plain[21] << 16 |
        (uint32_t)plain[22] << 8 | (uint32_t)plain[23];
    s->unlocked = true;
    s->owner = (s->secrets.p & 2u) != 0;
    s->weak_message = weak;
  }
  gsec_wipe(plain, sizeof plain);
  return result;
}

bool gpdf_security_weak(const gpdf_Security * s) {
  return s->public_key ? s->secrets.version < 5 || s->weak_message
                       : s->secrets.revision < 6;
}

/* ---- A handler to write with -------------------------------------------- */

GPDF_Result gpdf_security_random(void * context, void * out, size_t n) {
  (void)context;
  return gsec_random_bytes(out, n, NULL) == GSEC_OK ? GPDF_OK : GPDF_ERR_IO;
}

/* A password as revision 6 stores it. */
static GPDF_Result prepare(const char * password, size_t length,
    uint8_t out[PREPARED_MAX], size_t * made) {
  *made = 0;
  if (!password && length) {
    return GPDF_ERR_INVALID;
  }
  return guni_saslprep(password, length, 0, NULL, (char *)out, PREPARED_MAX,
             made) == GUNI_OK
      ? GPDF_OK
      : GPDF_ERR_INVALID;
}

/* Gathers the entries of one dictionary. */
typedef struct Entries {
  GPDF_Arena * arena;
  const GPDF_Object * keys[16];
  const GPDF_Object * values[16];
  size_t count;
  GPDF_Result result;
} Entries;

static void add(Entries * e, const char * key, GPDF_Result made,
    const GPDF_Object * value) {
  if (e->result == GPDF_OK) {
    e->result = made;
  }
  if (e->result == GPDF_OK) {
    e->result = gpdf_object_new_name(
        e->arena, key, strlen(key), &e->keys[e->count]);
  }
  if (e->result == GPDF_OK) {
    e->values[e->count++] = value;
  }
}

#define ADD(e, key, make) \
  do { \
    const GPDF_Object * value = NULL; \
    GPDF_Result made = (make); \
    add(e, key, made, value); \
  } while (0)
#define NAME(e, key, text) \
  ADD(e, key, gpdf_object_new_name((e)->arena, text, strlen(text), &value))
#define NUMBER(e, key, n) \
  ADD(e, key, gpdf_object_new_integer((e)->arena, n, &value))
#define STRING(e, key, bytes, n) \
  ADD(e, key, gpdf_object_new_string((e)->arena, bytes, n, &value))

static GPDF_Result close_entries(Entries * e, const GPDF_Object ** out) {
  return e->result != GPDF_OK
      ? e->result
      : gpdf_object_new_dictionary(
            e->arena, e->keys, e->values, e->count, out);
}

/* The public-key handler's dictionary, `recipients` an array of strings. */
static GPDF_Result public_key_dictionary(GPDF_Arena * arena,
    gpdf_Security * s, const GPDF_Object * recipients, uint32_t permissions,
    bool attachments_only) {
  Entries filter = {.arena = arena};
  Entries filters = {.arena = arena};
  Entries d = {.arena = arena};
  const GPDF_Object * made = NULL;

  NAME(&filter, "Type", "CryptFilter");
  NAME(&filter, "CFM", "AESV3");
  NUMBER(&filter, "Length", 256);
  NAME(&filter, "AuthEvent", attachments_only ? "EFOpen" : "DocOpen");
  add(&filter, "Recipients", GPDF_OK, recipients);
  if (!s->secrets.encrypt_metadata) {
    ADD(&filter, "EncryptMetadata",
        gpdf_object_new_boolean(arena, false, &value));
  }
  ADD(&filters, "DefaultCryptFilter", close_entries(&filter, &value));
  NAME(&d, "Filter", "Adobe.PubSec");
  NAME(&d, "SubFilter", "adbe.pkcs7.s5");
  NUMBER(&d, "V", 5);
  NUMBER(&d, "Length", 256);
  NUMBER(&d, "P", (int64_t)permissions - 0x100000000);
  if (!s->secrets.encrypt_metadata) {
    ADD(&d, "EncryptMetadata",
        gpdf_object_new_boolean(arena, false, &value));
  }
  ADD(&d, "CF", close_entries(&filters, &value));
  NAME(&d, "StmF", attachments_only ? "Identity" : "DefaultCryptFilter");
  NAME(&d, "StrF", attachments_only ? "Identity" : "DefaultCryptFilter");
  if (attachments_only) {
    NAME(&d, "EFF", "DefaultCryptFilter");
  }
  if (close_entries(&d, &made) == GPDF_OK) {
    s->dictionary = made;
  }
  return d.result;
}

/* The most messages: as many as the reading of a dictionary takes. */
#define GROUPS_MAX 64u

/* Bits 1, 7, 8 and 13 to 32 are one; bit 2 is the owner's.  Bit 13 clear would
 * ask a reader for ISO/TS 32004's message authentication code. */
static uint32_t recipient_permissions(const GPDF_Recipient * r) {
  return 0xFFFFF0C1u | (r->permissions & GPDF_PERMIT_ALL) |
      (r->owner ? 2u : 0u);
}

static bool recipients_sound(const GPDF_EncryptOptions * options) {
  const GPDF_Recipient * r = options->recipients;
  size_t i;
  size_t j;

  if (!r || options->user_password_length || options->owner_password_length ||
      options->permissions) {
    return false;
  }
  for (i = 0; i < options->recipient_count; i++) {
    if (!r[i].certificate || !r[i].certificate_length) {
      return false;
    }
    for (j = 0; j < i; j++) {
      if (r[j].certificate_length == r[i].certificate_length &&
          !memcmp(r[j].certificate, r[i].certificate,
              r[i].certificate_length)) {
        return false;
      }
    }
  }
  return true;
}

static GPDF_Result make_public_key(const GPDF_Allocator * a,
    GPDF_Arena * arena, const GPDF_EncryptOptions * options,
    GPDF_Random random, void * context, gpdf_Security * s) {
  const GPDF_Recipient * r = options->recipients;
  const GPDF_Object * messages[GROUPS_MAX];
  const GPDF_Object * list = NULL;
  uint8_t plain[GPDF_PUBSEC_PLAIN];
  uint32_t common = 0xFFFFFFFFu;
  const GPDF_Recipient ** group;
  size_t groups = 0;
  size_t i;
  size_t j;
  GPDF_Result result;

  if (!recipients_sound(options)) {
    return GPDF_ERR_INVALID;
  }
  if (options->recipient_count > SIZE_MAX / sizeof *group) {
    return GPDF_ERR_LIMIT;
  }
  group = a->malloc_fn(a->ctx, options->recipient_count * sizeof *group);
  if (!group) {
    return GPDF_ERR_OOM;
  }
  result = random(context, plain, 20);
  /* One message for each set of permissions, in the order they appear. */
  for (i = 0; result == GPDF_OK && i < options->recipient_count; i++) {
    uint32_t p = recipient_permissions(&r[i]);
    size_t count = 0;
    for (j = 0; j < i && recipient_permissions(&r[j]) != p; j++) {
    }
    if (j < i) {
      continue;
    }
    if (groups == GROUPS_MAX) {
      result = GPDF_ERR_LIMIT;
      break;
    }
    for (j = i; j < options->recipient_count; j++) {
      if (recipient_permissions(&r[j]) == p) {
        group[count++] = &r[j];
      }
    }
    plain[20] = (uint8_t)(p >> 24);
    plain[21] = (uint8_t)(p >> 16);
    plain[22] = (uint8_t)(p >> 8);
    plain[23] = (uint8_t)p;
    common &= p;
    result = gpdf_pubsec_seal(
        a, group, count, options->oaep, plain, arena, &messages[groups]);
    groups++;
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_array(arena, messages, groups, &list);
  }
  if (result == GPDF_OK) {
    result = gpdf_pubsec_key(5, 32, s->secrets.encrypt_metadata, plain,
        list->as.array.items, groups, s->key);
  }
  if (result == GPDF_OK) {
    s->public_key = true;
    s->recipients = list;
    s->secrets.p = common;
    result = public_key_dictionary(
        arena, s, list, common, options->attachments_only);
  }
  gsec_wipe(plain, sizeof plain);
  a->free_fn(a->ctx, group);
  return result;
}

static GPDF_Result dictionary_of(GPDF_Arena * arena, gpdf_Security * s,
    bool attachments_only) {
  Entries filter = {.arena = arena};
  Entries filters = {.arena = arena};
  Entries d = {.arena = arena};
  const GPDF_Object * made = NULL;
  int64_t p = s->secrets.p >= 0x80000000u
      ? (int64_t)s->secrets.p - 0x100000000
      : (int64_t)s->secrets.p;

  NAME(&filter, "CFM", "AESV3");
  NUMBER(&filter, "Length", 32);
  NAME(&filter, "AuthEvent", attachments_only ? "EFOpen" : "DocOpen");
  ADD(&filters, "StdCF", close_entries(&filter, &value));
  NAME(&d, "Filter", "Standard");
  NUMBER(&d, "V", 5);
  NUMBER(&d, "R", 6);
  NUMBER(&d, "Length", 256);
  NUMBER(&d, "P", p);
  STRING(&d, "O", s->secrets.o, 48);
  STRING(&d, "U", s->secrets.u, 48);
  STRING(&d, "OE", s->secrets.oe, 32);
  STRING(&d, "UE", s->secrets.ue, 32);
  STRING(&d, "Perms", s->secrets.perms, 16);
  if (!s->secrets.encrypt_metadata) {
    ADD(&d, "EncryptMetadata",
        gpdf_object_new_boolean(arena, false, &value));
  }
  ADD(&d, "CF", close_entries(&filters, &value));
  NAME(&d, "StmF", attachments_only ? "Identity" : "StdCF");
  NAME(&d, "StrF", attachments_only ? "Identity" : "StdCF");
  if (attachments_only) {
    NAME(&d, "EFF", "StdCF");
  }
  if (close_entries(&d, &made) == GPDF_OK) {
    s->dictionary = made;
  }
  return d.result;
}

GPDF_Result gpdf_security_make(const GPDF_Allocator * allocator,
    GPDF_Arena * arena, const GPDF_EncryptOptions * options,
    GPDF_Random random, void * context, gpdf_Security ** out) {
  uint8_t user[PREPARED_MAX];
  uint8_t owner[PREPARED_MAX];
  size_t user_length = 0;
  size_t owner_length = 0;
  gpdf_Security * s;
  GPDF_Result result;

  result = prepare(options->user_password, options->user_password_length,
      user, &user_length);
  if (result == GPDF_OK && !options->recipient_count) {
    result = prepare(options->owner_password, options->owner_password_length,
        owner, &owner_length);
  }
  if (result != GPDF_OK) {
    return result;
  }
  s = allocator->calloc_fn(allocator->ctx, 1, sizeof *s);
  if (!s) {
    return GPDF_ERR_OOM;
  }
  s->secrets.version = 5;
  s->secrets.revision = options->recipient_count ? 0 : 6;
  s->secrets.key_length = 32;
  /* Bits 7, 8 and 13 to 32 are one, 1 and 2 zero (table 22). */
  s->secrets.p = 0xFFFFF0C0u | (options->permissions & GPDF_PERMIT_ALL);
  s->secrets.encrypt_metadata = !options->leave_metadata;
  s->strings = s->streams =
      options->attachments_only ? GPDF_CRYPT_NONE : GPDF_CRYPT_AES_256;
  s->attachments = GPDF_CRYPT_AES_256;
  s->unlocked = true;
  s->owner = true;
  if (options->recipient_count) {
    result = make_public_key(allocator, arena, options,
        random ? random : gpdf_security_random, context, s);
  } else {
    result = gpdf_crypt_make(allocator, &s->secrets, user, user_length,
        owner_length ? owner : user,
        owner_length ? owner_length : user_length,
        random ? random : gpdf_security_random, context, s->key);
    if (result == GPDF_OK) {
      result = dictionary_of(arena, s, options->attachments_only);
    }
  }
  gsec_wipe(user, sizeof user);
  gsec_wipe(owner, sizeof owner);
  if (result != GPDF_OK) {
    gpdf_security_free(allocator, s);
    return result;
  }
  *out = s;
  return GPDF_OK;
}

GPDF_Result gpdf_security_copy(const GPDF_Allocator * allocator,
    GPDF_Arena * arena, const gpdf_Security * security, unsigned depth,
    gpdf_Security ** out) {
  gpdf_Security * s = allocator->malloc_fn(allocator->ctx, sizeof *s);
  GPDF_Result result;

  if (!s) {
    return GPDF_ERR_OOM;
  }
  *s = *security;
  s->id = NULL;
  s->secrets.id = NULL;
  s->secrets.id_length = 0;
  s->recipients = NULL; /* Writing opens nothing. */
  result = gpdf_object_copy(
      arena, security->dictionary, depth, &s->dictionary);
  if (result != GPDF_OK) {
    gpdf_security_free(allocator, s);
    return result;
  }
  *out = s;
  return GPDF_OK;
}

/* ---- Objects ------------------------------------------------------------ */

/* The crypt filter a stream names first among its filters, or NULL. */
static const GPDF_Object * own_filter(const GPDF_Object * dictionary,
    const GPDF_Object ** parameters) {
  const GPDF_Object * filter = gpdf_dictionary_find(dictionary, "Filter");
  const GPDF_Object * parms =
      gpdf_dictionary_find(dictionary, "DecodeParms");

  if (filter && filter->type == GPDF_OBJECT_ARRAY) {
    filter = gpdf_array_get(filter, 0);
    if (parms && parms->type == GPDF_OBJECT_ARRAY) {
      parms = gpdf_array_get(parms, 0);
    }
  }
  *parameters = parms;
  return name_is(filter, "Crypt") ? filter : NULL;
}

GPDF_CryptMethod gpdf_security_stream_method(
    const gpdf_Security * s, const GPDF_Object * dictionary) {
  const GPDF_Object * type = gpdf_dictionary_find(dictionary, "Type");
  const GPDF_Object * parameters = NULL;
  GPDF_CryptMethod method;

  if (name_is(type, "XRef")) {
    return GPDF_CRYPT_NONE;
  }
  if (own_filter(dictionary, &parameters)) {
    /* Its own choice, Identity where it says nothing. */
    const GPDF_Object * name =
        parameters ? gpdf_dictionary_find(parameters, "Name") : NULL;
    return filter_method(s->dictionary, name, &method) ? method
                                                       : GPDF_CRYPT_NONE;
  }
  if (name_is(type, "Metadata") && !s->secrets.encrypt_metadata) {
    return GPDF_CRYPT_NONE;
  }
  return name_is(type, "EmbeddedFile") ? s->attachments : s->streams;
}

/* One walk over an object, deciphering or enciphering. */
typedef struct Walk {
  const gpdf_Security * security;
  GPDF_Arena * arena;
  GPDF_Ref ref;
  unsigned depth_limit;
  GPDF_Random random; /* NULL to decipher. */
  void * context;
  bool sound;
} Walk;

static GPDF_Result walk(Walk * w, const GPDF_Object * object, unsigned depth,
    const GPDF_Object ** out);

static GPDF_Result walk_string(
    Walk * w, const GPDF_Object * object, const GPDF_Object ** out) {
  const gpdf_Security * s = w->security;
  size_t length = object->as.text.length;
  size_t room = w->random ? gpdf_crypt_encrypted_size(s->strings, length)
                          : length;
  const GPDF_Allocator * a = gpdf_arena_allocator(w->arena);
  uint8_t * bytes = a->malloc_fn(a->ctx, room ? room : 1);
  size_t made = 0;
  bool sound = true;
  GPDF_Result result;

  if (!bytes) {
    return GPDF_ERR_OOM;
  }
  result = w->random
      ? gpdf_crypt_encrypt(s->strings, s->key, s->secrets.key_length,
            w->ref.number, w->ref.generation, object->as.text.bytes, length,
            w->random, w->context, bytes, &made)
      : gpdf_crypt_decrypt(s->strings, s->key, s->secrets.key_length,
            w->ref.number, w->ref.generation, object->as.text.bytes, length,
            bytes, &made, &sound);
  if (result == GPDF_OK) {
    /* What is no ciphertext at all is taken as never encrypted. */
    if (!sound && !made) {
      *out = object;
    } else {
      result = gpdf_object_new_string(w->arena, bytes, made, out);
    }
    w->sound = w->sound && sound;
  }
  a->free_fn(a->ctx, bytes);
  return result;
}

/* A signature's `/Contents` is not encrypted (ISO 32000-2, 7.6.2). */
static bool left_alone(const GPDF_Object * dictionary, size_t index) {
  return name_is(dictionary->as.dictionary.keys[index], "Contents") &&
      gpdf_dictionary_find(dictionary, "ByteRange");
}

/* An array or dictionary, made anew only where something in it changed. */
static GPDF_Result walk_parts(Walk * w, const GPDF_Object * object,
    unsigned depth, const GPDF_Object ** out) {
  bool array = object->type == GPDF_OBJECT_ARRAY;
  size_t count =
      array ? object->as.array.count : object->as.dictionary.count;
  const GPDF_Object * const * items =
      array ? object->as.array.items : object->as.dictionary.values;
  const GPDF_Allocator * a = gpdf_arena_allocator(w->arena);
  const GPDF_Object ** made =
      a->malloc_fn(a->ctx, (count ? count : 1) * sizeof *made);
  GPDF_Result result = GPDF_OK;
  bool changed = false;
  size_t i;

  if (!made) {
    return GPDF_ERR_OOM;
  }
  for (i = 0; result == GPDF_OK && i < count; i++) {
    made[i] = items[i];
    /* A repeated key's earlier values are not written, and enciphering them
     * would draw vectors that a file without them does not. */
    if (array ||
        (!left_alone(object, i) &&
            !(w->random && gpdf_dictionary_superseded(object, i)))) {
      result = walk(w, items[i], depth + 1, &made[i]);
    }
    changed = changed || made[i] != items[i];
  }
  if (result == GPDF_OK) {
    if (!changed) {
      *out = object;
    } else if (array) {
      result = gpdf_object_new_array(w->arena, made, count, out);
    } else {
      result = gpdf_object_new_dictionary(
          w->arena, object->as.dictionary.keys, made, count, out);
    }
  }
  a->free_fn(a->ctx, made);
  return result;
}

static GPDF_Result walk(Walk * w, const GPDF_Object * object, unsigned depth,
    const GPDF_Object ** out) {
  *out = object;
  if (depth > w->depth_limit) {
    return GPDF_ERR_LIMIT;
  }
  switch (object->type) {
  case GPDF_OBJECT_STRING:
    return w->security->strings == GPDF_CRYPT_NONE
        ? GPDF_OK
        : walk_string(w, object, out);
  case GPDF_OBJECT_ARRAY:
  case GPDF_OBJECT_DICTIONARY:
    return walk_parts(w, object, depth, out);
  default:
    return GPDF_OK;
  }
}

/*
 * The dictionary of a stream deciphered through a crypt filter of its own,
 * without that filter: its data is plain now.
 */
static GPDF_Result without_filter(GPDF_Arena * arena,
    const GPDF_Object * dictionary, const GPDF_Object ** out) {
  const GPDF_Allocator * a = gpdf_arena_allocator(arena);
  size_t count = dictionary->as.dictionary.count;
  const GPDF_Object ** keys =
      a->malloc_fn(a->ctx, (count ? count * 2 : 1) * sizeof *keys);
  const GPDF_Object ** values;
  GPDF_Result result = GPDF_OK;
  size_t kept = 0;
  size_t i;

  if (!keys) {
    return GPDF_ERR_OOM;
  }
  values = keys + count;
  for (i = 0; result == GPDF_OK && i < count; i++) {
    const GPDF_Object * key = dictionary->as.dictionary.keys[i];
    const GPDF_Object * value = dictionary->as.dictionary.values[i];
    if (name_is(key, "Filter") || name_is(key, "DecodeParms")) {
      if (value->type != GPDF_OBJECT_ARRAY || value->as.array.count < 2) {
        continue;
      }
      result = gpdf_object_new_array(arena, value->as.array.items + 1,
          value->as.array.count - 1, &value);
    }
    keys[kept] = key;
    values[kept++] = value;
  }
  if (result == GPDF_OK) {
    result = gpdf_object_new_dictionary(arena, keys, values, kept, out);
  }
  a->free_fn(a->ctx, keys);
  return result;
}

GPDF_Result gpdf_security_open(const gpdf_Security * security,
    GPDF_Arena * arena, GPDF_Ref ref, const GPDF_Object * object,
    unsigned depth, const GPDF_Object ** out, bool * sound) {
  Walk w = {.security = security,
      .arena = arena,
      .ref = ref,
      .depth_limit = depth,
      .sound = true};
  const GPDF_Object * dictionary;
  const GPDF_Object * opened = NULL;
  const GPDF_Object * parameters = NULL;
  const uint8_t * data;
  size_t length;
  GPDF_CryptMethod method;
  GPDF_Result result;

  *sound = true;
  *out = object;
  /* Without the key there is nothing to do, and the dictionary stays. */
  if (!security->unlocked ||
      (security->number && ref.number == security->number)) {
    return GPDF_OK;
  }
  if (object->type != GPDF_OBJECT_STREAM) {
    result = walk(&w, object, 0, out);
    *sound = w.sound;
    return result;
  }
  dictionary = object->as.stream.dictionary;
  data = object->as.stream.bytes;
  length = object->as.stream.length;
  method = gpdf_security_stream_method(security, dictionary);
  if (name_is(gpdf_dictionary_find(dictionary, "Type"), "XRef")) {
    return GPDF_OK;
  }
  result = walk(&w, dictionary, 0, &opened);
  if (result == GPDF_OK && method != GPDF_CRYPT_NONE) {
    const GPDF_Allocator * a = gpdf_arena_allocator(arena);
    uint8_t * plain = a->malloc_fn(a->ctx, length ? length : 1);
    size_t made = 0;
    bool whole = true;
    if (!plain) {
      return GPDF_ERR_OOM;
    }
    result = gpdf_crypt_decrypt(method, security->key,
        security->secrets.key_length, ref.number, ref.generation, data,
        length, plain, &made, &whole);
    if (result == GPDF_OK && own_filter(dictionary, &parameters)) {
      result = without_filter(arena, opened, &opened);
    }
    if (result == GPDF_OK) {
      result = gpdf_object_new_stream(arena, opened, plain, made, out);
    }
    w.sound = w.sound && whole;
    a->free_fn(a->ctx, plain);
  } else if (result == GPDF_OK && opened != dictionary) {
    result = gpdf_object_new_stream(arena, opened, data, length, out);
  }
  *sound = w.sound;
  return result;
}

GPDF_Result gpdf_security_close(const gpdf_Security * security,
    GPDF_Arena * arena, GPDF_Ref ref, const GPDF_Object * object,
    unsigned depth, GPDF_Random random, void * context,
    const GPDF_Object ** out) {
  Walk w = {.security = security,
      .arena = arena,
      .ref = ref,
      .depth_limit = depth,
      .random = random ? random : gpdf_security_random,
      .context = context,
      .sound = true};
  const GPDF_Object * closed = NULL;
  GPDF_Result result;

  if (object->type != GPDF_OBJECT_STREAM) {
    return walk(&w, object, 0, out);
  }
  *out = object;
  /* What opening leaves in clear stays so: a stray cross-reference stream's
   * strings too, or each save would encrypt them once more. */
  if (name_is(gpdf_dictionary_find(object->as.stream.dictionary, "Type"),
          "XRef")) {
    return GPDF_OK;
  }
  result = walk(&w, object->as.stream.dictionary, 0, &closed);
  if (result == GPDF_OK && closed != object->as.stream.dictionary) {
    result = gpdf_object_new_stream(arena, closed, object->as.stream.bytes,
        object->as.stream.length, out);
  }
  return result;
}
