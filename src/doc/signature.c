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
 * Signatures (12.8): finding them, checking that what they leave unsigned is
 * their own value and nothing else, and verifying the message in it.
 */

#include "doc.h"
#include "shared.h"
#include "source.h"

#include "../object/internal.h"
#include "../object/lex.h"

#include <ghoti.io/certificate/cms.h>
#include <ghoti.io/certificate/tsp.h>
#include <ghoti.io/certificate/x509.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/signature.h>
#include <ghoti.io/security/rsa.h>
#include <ghoti.io/security/sha1.h>
#include <ghoti.io/security/sha256.h>
#include <ghoti.io/security/sha384.h>
#include <ghoti.io/security/sha512.h>

#include <string.h>

/* What is read of the file at once when it is digested. */
#define PIECE ((uint64_t)65536)

/* How deep the object holding a signature's value is followed. */
#define DEEPEST 64

/* ---- Finding ------------------------------------------------------------ */

/* The `index`th signature field with a value, or with SIZE_MAX count them.
 * `*value` is its `/V`, resolved. */
static GPDF_Result find(GPDF_Doc * doc, size_t index, size_t * count,
    GPDF_Field * field, size_t * at, const GPDF_Object ** value) {
  size_t fields = 0;
  size_t seen = 0;
  size_t i;
  GPDF_Result result = gpdf_doc_field_count(doc, &fields);

  for (i = 0; result == GPDF_OK && i < fields; i++) {
    const GPDF_Object * v = NULL;
    result = gpdf_doc_field(doc, i, field);
    if (result != GPDF_OK || field->type != GPDF_FIELD_SIGNATURE) {
      continue;
    }
    result = gpdf_doc_dictionary_get(doc, field->dictionary, "V", &v);
    if (result != GPDF_OK ||
        gpdf_object_type(v) != GPDF_OBJECT_DICTIONARY) {
      continue;
    }
    if (seen++ == index) {
      *at = i;
      *value = v;
      return GPDF_OK;
    }
  }
  if (count) {
    *count = seen;
    return result;
  }
  return result == GPDF_OK ? GPDF_ERR_INVALID : result;
}

GPDF_Result gpdf_doc_signature_count(GPDF_Doc * doc, size_t * out) {
  GPDF_Field field;
  const GPDF_Object * value = NULL;
  size_t at = 0;

  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  *out = 0;
  return find(doc, SIZE_MAX, out, &field, &at, &value);
}

static GPDF_SignatureFormat format_of(const GPDF_Object * name) {
  static const struct {
    const char * name;
    GPDF_SignatureFormat format;
  } formats[] = {
      {"adbe.pkcs7.detached", GPDF_SIGNATURE_PKCS7_DETACHED},
      {"ETSI.CAdES.detached", GPDF_SIGNATURE_CADES},
      {"adbe.pkcs7.sha1", GPDF_SIGNATURE_PKCS7_SHA1},
      {"adbe.x509.rsa_sha1", GPDF_SIGNATURE_X509_RSA_SHA1},
      {"ETSI.RFC3161", GPDF_SIGNATURE_TIMESTAMP},
  };
  size_t i;
  for (i = 0; i < sizeof formats / sizeof *formats; i++) {
    if (gpdf_name_is(name, formats[i].name)) {
      return formats[i].format;
    }
  }
  return GPDF_SIGNATURE_OTHER;
}

/* `/P` of a DocMDP transform among `/Reference`. */
static GPDF_Result permits(
    GPDF_Doc * doc, const GPDF_Object * value, int * out) {
  const GPDF_Object * references = NULL;
  size_t i;
  GPDF_Result result =
      gpdf_doc_dictionary_get(doc, value, "Reference", &references);

  for (i = 0; result == GPDF_OK && i < gpdf_array_count(references); i++) {
    const GPDF_Object * reference = NULL;
    const GPDF_Object * method = NULL;
    const GPDF_Object * parameters = NULL;
    const GPDF_Object * level = NULL;
    int64_t p = 2;
    result = gpdf_doc_get(doc, gpdf_array_get(references, i), &reference);
    if (result == GPDF_OK) {
      result = gpdf_doc_dictionary_get(
          doc, reference, "TransformMethod", &method);
    }
    if (result != GPDF_OK || !gpdf_name_is(method, "DocMDP")) {
      continue;
    }
    result = gpdf_doc_dictionary_get(
        doc, reference, "TransformParams", &parameters);
    if (result == GPDF_OK) {
      result = gpdf_doc_dictionary_get(doc, parameters, "P", &level);
    }
    (void)gpdf_object_integer(level, &p);
    *out = p >= 1 && p <= 3 ? (int)p : 2;
  }
  return result;
}

GPDF_Result gpdf_doc_signature(
    GPDF_Doc * doc, size_t index, GPDF_Signature * out) {
  GPDF_Field field;
  const GPDF_Object * value = NULL;
  const GPDF_Object * entry = NULL;
  size_t at = 0;
  unsigned i;
  GPDF_Result result;

  if (!doc || !out || index == SIZE_MAX) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  result = find(doc, index, NULL, &field, &at, &value);
  if (result != GPDF_OK) {
    return result;
  }
  out->field = at;
  out->name = field.name;
  out->dictionary = value;
  result = gpdf_doc_dictionary_get(doc, value, "SubFilter", &entry);
  if (result != GPDF_OK) {
    return result;
  }
  out->format = format_of(entry);
  result = gpdf_doc_dictionary_get(doc, value, "ByteRange", &entry);
  if (result != GPDF_OK) {
    return result;
  }
  out->has_byte_range = gpdf_array_count(entry) == 4;
  for (i = 0; out->has_byte_range && i < 4; i++) {
    const GPDF_Object * number = NULL;
    int64_t whole = -1;
    result = gpdf_doc_get(doc, gpdf_array_get(entry, i), &number);
    if (result != GPDF_OK) {
      return result;
    }
    if (gpdf_object_integer(number, &whole) != GPDF_OK || whole < 0) {
      out->has_byte_range = false;
    } else {
      out->byte_range[i] = (uint64_t)whole;
    }
  }
  return permits(doc, value, &out->permits);
}

/* ---- The gap ------------------------------------------------------------ */

/* Two ranges from the start of the file that leave room between them for a
 * hexadecimal string. */
static bool ranges_fit(const uint64_t * r, uint64_t size) {
  return r[0] == 0 && r[1] > 0 && r[2] > r[1] + 1 && r[2] <= size &&
      r[3] <= size - r[2];
}

/*
 * That the bytes from `from` to `to` are the hexadecimal string `/Contents` of
 * a dictionary with a `/ByteRange`, in the object that starts at `object`.
 * The object is read as it is in the file, so that the string is found where
 * it is and not where one like it could be.  `*message` receives its bytes.
 */
static GPDF_Result gap_is_contents(GPDF_Doc * doc, uint64_t object,
    uint64_t from, uint64_t to, uint8_t ** message, size_t * length) {
  gpdf_View view;
  gpdf_Lexer lexer;
  gpdf_Token token;
  struct {
    bool range;    /* It has `/ByteRange`, */
    bool contents; /* and `/Contents` is the gap. */
    bool wants;    /* The last name was `/Contents`, awaiting its value. */
  } open[DEEPEST];
  unsigned depth = 0;
  bool found = false;
  GPDF_Result result;

  if (object >= from) {
    return GPDF_OK;
  }
  result = gpdf_source_view(
      doc->source, doc->allocator, object, to - object + 8192, &view);
  if (result != GPDF_OK) {
    return result;
  }
  gpdf_lexer_init(
      &lexer, view.data, view.length, doc->allocator, &doc->limits);
  memset(open, 0, sizeof open);
  while (!found) {
    result = gpdf_lex(&lexer, &token);
    if (result != GPDF_OK || token.type == GPDF_TOKEN_END ||
        (token.type == GPDF_TOKEN_KEYWORD &&
            (gpdf_token_is(&token, "endobj") ||
                gpdf_token_is(&token, "stream")))) {
      break;
    }
    if (token.type == GPDF_TOKEN_DICT_OPEN) {
      if (depth == DEEPEST) {
        break;
      }
      memset(&open[depth++], 0, sizeof open[0]);
    } else if (token.type == GPDF_TOKEN_DICT_CLOSE) {
      if (!depth) {
        break;
      }
      depth--;
      found = open[depth].range && open[depth].contents;
    } else if (depth && token.type == GPDF_TOKEN_NAME) {
      open[depth - 1].range |= token.length == 9 &&
          !memcmp(token.bytes, "ByteRange", 9);
      open[depth - 1].wants =
          token.length == 8 && !memcmp(token.bytes, "Contents", 8);
    } else if (depth && open[depth - 1].wants) {
      open[depth - 1].wants = false;
      if (token.type == GPDF_TOKEN_STRING && object + token.offset == from &&
          object + lexer.position == to && view.data[token.offset] == '<') {
        uint8_t * copy = doc->allocator->malloc_fn(
            doc->allocator->ctx, token.length + 1);
        if (!copy) {
          result = GPDF_ERR_OOM;
          break;
        }
        memcpy(copy, token.bytes, token.length);
        doc->allocator->free_fn(doc->allocator->ctx, *message);
        *message = copy;
        *length = token.length;
        open[depth - 1].contents = true;
      }
    }
  }
  gpdf_lexer_clear(&lexer);
  gpdf_view_release(&view, doc->allocator);
  if (!found) {
    doc->allocator->free_fn(doc->allocator->ctx, *message);
    *message = NULL;
    *length = 0;
  }
  return result == GPDF_ERR_OOM || result == GPDF_ERR_IO ? result : GPDF_OK;
}

/* ---- Digests ------------------------------------------------------------ */

typedef struct Digest {
  uint32_t hash;
  union {
    GSEC_Sha1 sha1;
    GSEC_Sha256 sha256;
    GSEC_Sha384 sha384;
    GSEC_Sha512 sha512;
  } as;
} Digest;

/* The length of `hash`'s digests; 0 for one not computed here. */
static size_t digest_length(uint32_t hash) {
  return hash == GSEC_RSA_SHA1 ? 20
      : hash == GSEC_RSA_SHA256 ? 32
      : hash == GSEC_RSA_SHA384 ? 48
      : hash == GSEC_RSA_SHA512 ? 64
                                : 0;
}

static bool digest_step(Digest * d, const void * data, size_t length) {
  switch (d->hash) {
  case GSEC_RSA_SHA1:
    return gsec_sha1_update(&d->as.sha1, data, length) == GSEC_OK;
  case GSEC_RSA_SHA256:
    return gsec_sha256_update(&d->as.sha256, data, length) == GSEC_OK;
  case GSEC_RSA_SHA384:
    return gsec_sha384_update(&d->as.sha384, data, length) == GSEC_OK;
  default:
    return gsec_sha512_update(&d->as.sha512, data, length) == GSEC_OK;
  }
}

/* The digest of the two ranges. */
static GPDF_Result digest_of(
    GPDF_Doc * doc, const uint64_t * r, uint32_t hash, uint8_t * out) {
  Digest d;
  GPDF_Result result = GPDF_OK;
  bool sound;
  unsigned part;

  memset(&d, 0, sizeof d);
  d.hash = hash;
  sound = (hash == GSEC_RSA_SHA1 ? gsec_sha1_init(&d.as.sha1)
                 : hash == GSEC_RSA_SHA256 ? gsec_sha256_init(&d.as.sha256)
                 : hash == GSEC_RSA_SHA384 ? gsec_sha384_init(&d.as.sha384)
                                           : gsec_sha512_init(&d.as.sha512)) ==
      GSEC_OK;
  for (part = 0; sound && result == GPDF_OK && part < 4; part += 2) {
    uint64_t at = r[part];
    uint64_t left = r[part + 1];
    while (sound && left) {
      gpdf_View view;
      result = gpdf_source_view(doc->source, doc->allocator, at,
          left < PIECE ? left : PIECE, &view);
      if (result != GPDF_OK) {
        break;
      }
      sound = view.length && digest_step(&d, view.data, view.length);
      at += view.length;
      left -= view.length < left ? view.length : left;
      gpdf_view_release(&view, doc->allocator);
    }
  }
  if (sound) {
    sound = (hash == GSEC_RSA_SHA1 ? gsec_sha1_final(&d.as.sha1, out)
                   : hash == GSEC_RSA_SHA256
                   ? gsec_sha256_final(&d.as.sha256, out)
                   : hash == GSEC_RSA_SHA384
                   ? gsec_sha384_final(&d.as.sha384, out)
                   : gsec_sha512_final(&d.as.sha512, out)) == GSEC_OK;
  }
  return result != GPDF_OK ? result : sound ? GPDF_OK : GPDF_ERR_INVALID;
}

/* ---- Verifying ---------------------------------------------------------- */

static GPDF_Result from_certificate(GCERT_Result result) {
  return result == GCERT_ERR_OOM ? GPDF_ERR_OOM : GPDF_OK;
}

static GPDF_Result keep_certificate(GPDF_Doc * doc, const void * der,
    size_t length, GPDF_SignatureReport * out) {
  if (!length) {
    return GPDF_OK;
  }
  out->certificate = doc->allocator->malloc_fn(doc->allocator->ctx, length);
  if (!out->certificate) {
    return GPDF_ERR_OOM;
  }
  memcpy(out->certificate, der, length);
  out->certificate_len = length;
  return GPDF_OK;
}

static GPDF_Result keep(GPDF_Doc * doc, const void * der, size_t length,
    unsigned char ** out, size_t * out_length) {
  if (!length) {
    return GPDF_OK;
  }
  *out = doc->allocator->malloc_fn(doc->allocator->ctx, length);
  if (!*out) {
    return GPDF_ERR_OOM;
  }
  memcpy(*out, der, length);
  *out_length = length;
  return GPDF_OK;
}

/* What a token's report says of it. */
static void stamp_of(const GCERT_TspToken * token,
    const GCERT_TspReport * report, GPDF_SignatureReport * out) {
  out->stamped = true;
  out->stamp_time = gcert_tsp_token_info(token)->gen_time;
  out->stamp_problems = report->problems;
  out->stamp_weaknesses = report->signer.weaknesses |
      (report->weaknesses & GCERT_TSP_WEAK_IMPRINT ? GCERT_CMS_WEAK_DIGEST
                                                    : 0);
}

/* The time-stamp over a signature, the first of them where there are several.
 * One that cannot be read is one that does not verify. */
static GPDF_Result signature_stamp(GPDF_Doc * doc,
    const GCERT_CmsSigner * signer, GPDF_SignatureReport * out) {
  size_t cursor = 0;
  const GCERT_CmsAttribute * attribute = NULL;
  GCERT_Result made =
      gcert_cms_signature_timestamp_next(signer, &cursor, &attribute);
  if (made != GCERT_OK || !attribute || !attribute->value_count) {
    return from_certificate(made);
  }
  GCERT_TspToken * token = NULL;
  made = gcert_tsp_token_parse(doc->allocator,
      attribute->values[0].encoding, attribute->values[0].encoding_len, 0,
      NULL, &token);
  GCERT_TspVerifyInput input;
  GCERT_TspReport report;
  memset(&input, 0, sizeof input);
  input.allow_sha1 = 1;
  if (made == GCERT_OK) {
    made = gcert_tsp_token_verify_signature(token, signer, &input, &report);
  }
  GPDF_Result result = from_certificate(made);
  if (made == GCERT_OK) {
    stamp_of(token, &report, out);
    result = keep(doc, report.signer.certificate,
        report.signer.certificate_len, &out->stamp_certificate,
        &out->stamp_certificate_len);
  }
  else {
    out->stamped = true;
    out->stamp_problems = GCERT_TSP_PROBLEM_SIGNATURE;
  }
  gcert_tsp_token_free(token);
  return result;
}

/* `ETSI.RFC3161`: a token whose imprint is of the ranges. */
static GPDF_Result verify_stamp(GPDF_Doc * doc,
    const GPDF_Signature * signature, const uint8_t * message, size_t length,
    GPDF_SignatureReport * out) {
  GCERT_TspToken * token = NULL;
  GCERT_Result made = gcert_tsp_token_parse(doc->allocator, message, length,
      GCERT_CMS_ZERO_PADDED, NULL, &token);
  if (made != GCERT_OK) {
    out->problems |= made == GCERT_ERR_UNSUPPORTED ? GPDF_SIGNATURE_UNSUPPORTED
                                                   : GPDF_SIGNATURE_MALFORMED;
    return from_certificate(made);
  }
  const uint32_t hash = gcert_tsp_token_info(token)->hash;
  uint8_t digest[64];
  GCERT_TspVerifyInput input;
  GCERT_TspReport report;
  GPDF_Result result = GPDF_OK;
  memset(&input, 0, sizeof input);
  input.allow_sha1 = 1;
  if (digest_length(hash)) {
    result = digest_of(doc, signature->byte_range, hash, digest);
    input.digest = digest;
    input.digest_len = digest_length(hash);
    input.digest_hash = hash;
  }
  if (result == GPDF_OK) {
    made = gcert_tsp_token_verify(token, &input, &report);
    result = from_certificate(made);
    if (made != GCERT_OK) {
      out->problems |= GPDF_SIGNATURE_MALFORMED;
    }
    else if (result == GPDF_OK) {
      stamp_of(token, &report, out);
      out->weaknesses = out->stamp_weaknesses;
      out->integrity = report.problems & GCERT_TSP_PROBLEM_IMPRINT_UNCHECKED
          ? GPDF_INTEGRITY_NOT_CHECKABLE
          : report.problems & GCERT_TSP_PROBLEM_IMPRINT
          ? GPDF_INTEGRITY_ALTERED
          : GPDF_INTEGRITY_INTACT;
      out->signature =
          report.signer.signature == GCERT_CMS_SIGNATURE_VERIFIES
          ? GPDF_VERDICT_VERIFIES
          : report.signer.signature == GCERT_CMS_SIGNATURE_FAILS
          ? GPDF_VERDICT_FAILS
          : GPDF_VERDICT_UNSUPPORTED;
      result = keep_certificate(doc, report.signer.certificate,
          report.signer.certificate_len, out);
    }
  }
  gcert_tsp_token_free(token);
  return result;
}

/* A CMS message: detached over the ranges, or holding their SHA-1. */
static GPDF_Result verify_cms(GPDF_Doc * doc, const GPDF_Signature * signature,
    const uint8_t * message, size_t length, GPDF_SignatureReport * out) {
  const bool holds_sha1 = signature->format == GPDF_SIGNATURE_PKCS7_SHA1;
  GCERT_Cms * cms = NULL;
  const GCERT_CmsSignedData * data;
  GCERT_CmsVerifyInput input;
  GCERT_CmsSignerReport report;
  uint8_t digest[64];
  GPDF_Result result = GPDF_OK;
  GCERT_Result made = gcert_cms_parse(doc->allocator, message, length,
      GCERT_CMS_ZERO_PADDED, NULL, &cms);

  if (made != GCERT_OK) {
    out->problems |= made == GCERT_ERR_UNSUPPORTED ? GPDF_SIGNATURE_UNSUPPORTED
                                                   : GPDF_SIGNATURE_MALFORMED;
    return from_certificate(made);
  }
  data = gcert_cms_signed_data(cms);
  memset(&input, 0, sizeof input);
  memset(&report, 0, sizeof report);
  if (data->signer_count != 1 || data->signers_not_understood) {
    out->problems |= GPDF_SIGNATURE_SIGNERS;
  } else if (holds_sha1 ? data->detached : !data->detached) {
    out->problems |= GPDF_SIGNATURE_MALFORMED;
  } else {
    /* Asked once with nothing to compare, for the digest it names. */
    made = gcert_cms_verify_signer(cms, 0, NULL, &report);
    if (made == GCERT_OK && !holds_sha1 && digest_length(report.hash)) {
      result = digest_of(doc, signature->byte_range, report.hash, digest);
      input.content_digest = digest;
      input.content_digest_len = digest_length(report.hash);
      input.content_hash = report.hash;
      if (result == GPDF_OK) {
        made = gcert_cms_verify_signer(cms, 0, &input, &report);
      }
    }
    if (made != GCERT_OK) {
      out->problems |= GPDF_SIGNATURE_MALFORMED;
      result = result == GPDF_OK ? from_certificate(made) : result;
    } else if (result == GPDF_OK) {
      out->integrity = report.integrity == GCERT_CMS_INTEGRITY_INTACT
          ? GPDF_INTEGRITY_INTACT
          : report.integrity == GCERT_CMS_INTEGRITY_ALTERED
          ? GPDF_INTEGRITY_ALTERED
          : GPDF_INTEGRITY_NOT_CHECKABLE;
      out->signature = report.signature == GCERT_CMS_SIGNATURE_VERIFIES
          ? GPDF_VERDICT_VERIFIES
          : report.signature == GCERT_CMS_SIGNATURE_FAILS
          ? GPDF_VERDICT_FAILS
          : report.signature == GCERT_CMS_SIGNATURE_UNSUPPORTED
          ? GPDF_VERDICT_UNSUPPORTED
          : GPDF_VERDICT_NOT_CHECKED;
      out->cms_problems = report.problems;
      out->weaknesses = report.weaknesses;
      if (holds_sha1) {
        /* The message's own content is what was signed; it is the file that
         * has to match it. */
        out->weaknesses |= GCERT_CMS_WEAK_DIGEST;
        result = digest_of(
            doc, signature->byte_range, GSEC_RSA_SHA1, digest);
        if (result == GPDF_OK &&
            (data->content_len != 20 || memcmp(data->content, digest, 20))) {
          out->integrity = GPDF_INTEGRITY_ALTERED;
        }
      }
      out->has_claimed_time = data->signers[0].has_signing_time != 0;
      out->claimed_time = data->signers[0].signing_time;
      if (result == GPDF_OK) {
        result = keep_certificate(
            doc, report.certificate, report.certificate_len, out);
      }
      if (result == GPDF_OK) {
        result = signature_stamp(doc, &data->signers[0], out);
      }
    }
  }
  gcert_cms_free(cms);
  return result;
}

/* The contents of a DER OCTET STRING at the start of `data`. */
static bool octet_string(const uint8_t * data, size_t length,
    const uint8_t ** out, size_t * out_length) {
  size_t size;
  size_t at = 2;
  if (length < 2 || data[0] != 0x04) {
    return false;
  }
  size = data[1];
  if (size > 0x80 && size <= 0x83 && length >= 2 + (size & 0x7F)) {
    size_t n = size & 0x7F;
    size = 0;
    while (n--) {
      size = size << 8 | data[at++];
    }
  } else if (size >= 0x80) {
    return false;
  }
  if (size > length - at) {
    return false;
  }
  *out = data + at;
  *out_length = size;
  return true;
}

/* A bare RSA signature of the SHA-1 of the ranges, its certificate in
 * `/Cert`. */
static GPDF_Result verify_rsa_sha1(GPDF_Doc * doc,
    const GPDF_Signature * signature, const uint8_t * message, size_t length,
    GPDF_SignatureReport * out) {
  const GPDF_Object * certificates = NULL;
  const uint8_t * der = NULL;
  const uint8_t * bytes = NULL;
  size_t der_length = 0;
  size_t size = 0;
  GCERT_X509 x509;
  uint8_t digest[20];
  GSEC_Result verified;
  GPDF_Result result = gpdf_doc_dictionary_get(
      doc, signature->dictionary, "Cert", &certificates);

  if (result == GPDF_OK &&
      gpdf_object_type(certificates) == GPDF_OBJECT_ARRAY) {
    result = gpdf_doc_get(
        doc, gpdf_array_get(certificates, 0), &certificates);
  }
  if (result != GPDF_OK) {
    return result;
  }
  if (gpdf_object_string(certificates, &der, &der_length) != GPDF_OK ||
      gcert_x509_parse(der, der_length, &x509) != GCERT_OK ||
      x509.key != GCERT_X509_RSA) {
    out->problems |= GPDF_SIGNATURE_CERTIFICATE;
    return GPDF_OK;
  }
  if (!octet_string(message, length, &bytes, &size)) {
    out->problems |= GPDF_SIGNATURE_MALFORMED;
    return GPDF_OK;
  }
  result = digest_of(doc, signature->byte_range, GSEC_RSA_SHA1, digest);
  if (result != GPDF_OK) {
    return result;
  }
  verified = gsec_rsa_pkcs1_v15_verify_digest(GSEC_RSA_SHA1, x509.n,
      x509.n_len, x509.e, x509.e_len, digest, sizeof digest, bytes, size);
  if (verified == GSEC_ERR_OOM) {
    return GPDF_ERR_OOM;
  }
  /* The one check answers both, or neither. */
  out->signature =
      verified == GSEC_OK ? GPDF_VERDICT_VERIFIES : GPDF_VERDICT_FAILS;
  out->integrity = verified == GSEC_OK ? GPDF_INTEGRITY_INTACT
                                       : GPDF_INTEGRITY_NOT_CHECKABLE;
  out->weaknesses = GCERT_CMS_WEAK_DIGEST |
      (x509.n_len < GCERT_X509_RSA_MIN_BITS / 8 ? GCERT_CMS_WEAK_RSA_KEY : 0);
  return keep_certificate(doc, der, der_length, out);
}

/* Whether nothing but the end of a line follows `at`. */
static GPDF_Result ends_the_file(GPDF_Doc * doc, uint64_t at, bool * out) {
  gpdf_View view;
  GPDF_Result result;
  size_t i;

  *out = false;
  if (doc->source->size - at > 2) {
    return GPDF_OK;
  }
  result = gpdf_source_view(doc->source, doc->allocator, at, 2, &view);
  if (result != GPDF_OK) {
    return result;
  }
  *out = true;
  for (i = 0; i < view.length; i++) {
    *out &= view.data[i] == '\r' || view.data[i] == '\n';
  }
  gpdf_view_release(&view, doc->allocator);
  return GPDF_OK;
}

/* Where the object holding the value of the field's signature starts. */
static bool holder_of(
    const GPDF_Doc * doc, const GPDF_Field * field, uint64_t * out) {
  const GPDF_Object * v = gpdf_dictionary_find(field->dictionary, "V");
  GPDF_Ref ref = field->ref;
  size_t slot;

  (void)gpdf_object_reference(v, &ref);
  slot = ref.number ? gpdf_doc_named(doc, ref) : doc->slot_count;
  if (slot >= doc->slot_count ||
      doc->slots[slot].kind != GPDF_ENTRY_OFFSET) {
    return false;
  }
  *out = doc->base + doc->slots[slot].where;
  return true;
}

GPDF_Result gpdf_doc_signature_verify(
    GPDF_Doc * doc, size_t index, GPDF_SignatureReport * out) {
  GPDF_Signature signature;
  GPDF_Field field;
  uint8_t * message = NULL;
  size_t length = 0;
  uint64_t object = 0;
  GPDF_Result result;
  const uint64_t * r = signature.byte_range;

  if (!out) {
    return GPDF_ERR_INVALID;
  }
  memset(out, 0, sizeof *out);
  result = gpdf_doc_signature(doc, index, &signature);
  if (result != GPDF_OK) {
    return result;
  }
  if (!signature.has_byte_range || !ranges_fit(r, doc->source->size)) {
    out->problems |= GPDF_SIGNATURE_BYTE_RANGE;
  } else {
    out->covered = r[2] + r[3];
    result = ends_the_file(doc, out->covered, &out->whole_file);
  }
  if (result == GPDF_OK && gpdf_doc_is_repaired(doc)) {
    out->problems |= GPDF_SIGNATURE_REPAIRED;
  }
  if (result != GPDF_OK || out->problems) {
    return result;
  }
  result = gpdf_doc_field(doc, signature.field, &field);
  if (result == GPDF_OK && holder_of(doc, &field, &object)) {
    result = gap_is_contents(doc, object, r[1], r[2], &message, &length);
  }
  if (result == GPDF_OK && !message) {
    out->problems |= GPDF_SIGNATURE_GAP;
  } else if (result == GPDF_OK) {
    switch (signature.format) {
    case GPDF_SIGNATURE_PKCS7_DETACHED:
    case GPDF_SIGNATURE_CADES:
    case GPDF_SIGNATURE_PKCS7_SHA1:
      result = verify_cms(doc, &signature, message, length, out);
      break;
    case GPDF_SIGNATURE_X509_RSA_SHA1:
      result = verify_rsa_sha1(doc, &signature, message, length, out);
      break;
    case GPDF_SIGNATURE_TIMESTAMP:
      result = verify_stamp(doc, &signature, message, length, out);
      break;
    default:
      out->problems |= GPDF_SIGNATURE_UNSUPPORTED;
      out->signature = GPDF_VERDICT_UNSUPPORTED;
    }
  }
  doc->allocator->free_fn(doc->allocator->ctx, message);
  if (result != GPDF_OK) {
    gpdf_signature_report_clear(doc, out);
  }
  return result;
}

void gpdf_signature_report_clear(
    GPDF_Doc * doc, GPDF_SignatureReport * report) {
  if (doc && report) {
    doc->allocator->free_fn(doc->allocator->ctx, report->certificate);
    doc->allocator->free_fn(doc->allocator->ctx, report->stamp_certificate);
    memset(report, 0, sizeof *report);
  }
}

/* ---- Revisions ---------------------------------------------------------- */

/* Where the file ended once the section at `from` was written: after the
 * next `%%EOF` and its end of line. */
static GPDF_Result end_after(GPDF_Doc * doc, uint64_t from, uint64_t * out) {
  uint64_t at = from;

  *out = doc->source->size;
  while (at < doc->source->size) {
    gpdf_View view;
    size_t i;
    GPDF_Result result =
        gpdf_source_view(doc->source, doc->allocator, at, PIECE, &view);
    if (result != GPDF_OK) {
      return result;
    }
    for (i = 0; i + 5 <= view.length; i++) {
      if (!memcmp(view.data + i, "%%EOF", 5)) {
        size_t end = i + 5;
        /* The marker may end the piece; the line's end is then left out. */
        end += end < view.length && view.data[end] == '\r';
        end += end < view.length && view.data[end] == '\n';
        *out = at + end;
        gpdf_view_release(&view, doc->allocator);
        return GPDF_OK;
      }
    }
    i = view.length;
    gpdf_view_release(&view, doc->allocator);
    if (at + i >= doc->source->size || i < 5) {
      break;
    }
    at += i - 4;
  }
  return GPDF_OK;
}

/* The revision `wanted`, or with SIZE_MAX how many.  A section that was
 * written with an older one still after it, as a linearized file's first is,
 * ends no revision. */
static GPDF_Result revision(
    GPDF_Doc * doc, size_t wanted, size_t * count, uint64_t * length) {
  uint64_t older = 0;
  size_t seen = 0;
  size_t i;

  for (i = doc->repaired ? 0 : doc->section_count; i-- > 0;) {
    uint64_t end = 0;
    GPDF_Result result = end_after(doc, doc->sections[i], &end);
    if (result != GPDF_OK) {
      return result;
    }
    if (end <= older) {
      continue;
    }
    older = end;
    if (seen++ == wanted) {
      *length = end;
      return GPDF_OK;
    }
  }
  if (count) {
    *count = seen;
    return GPDF_OK;
  }
  return GPDF_ERR_INVALID;
}

GPDF_Result gpdf_doc_revision_count(GPDF_Doc * doc, size_t * out) {
  uint64_t length = 0;
  if (!doc || !out) {
    return GPDF_ERR_INVALID;
  }
  *out = 0;
  return revision(doc, SIZE_MAX, out, &length);
}

GPDF_Result gpdf_doc_revision_length(
    GPDF_Doc * doc, size_t index, uint64_t * out) {
  if (!doc || !out || index == SIZE_MAX) {
    return GPDF_ERR_INVALID;
  }
  return revision(doc, index, NULL, out);
}
