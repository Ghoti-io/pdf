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
 * Trust in a signer's certificate: the path, and whether it is revoked.
 */

#include <ghoti.io/pdf/signature.h>
#include <ghoti.io/pdf/source.h>
#include <ghoti.io/pdf/trust.h>

#include <ghoti.io/certificate/cms.h>
#include <ghoti.io/certificate/x509.h>

#include "shared.h"

#include <string.h>

#define MOST_CERTIFICATES 128
/* Document time-stamps read in one file; each costs a digest of its bytes. */
#define MOST_STAMPS 32
/* Streams of evidence read from one /DSS. */
#define MOST_STREAMS (MOST_CERTIFICATES + GCERT_REVOCATION_ANSWERS_MAX)

/* Evidence gathered: certificates for the path, and lists and responses,
 * all copies. */
typedef struct {
  /* The document being read: the one asked about, or it as of a revision. */
  GPDF_Doc * doc;
  const GPDF_Allocator * allocator;
  const void * pool[MOST_CERTIFICATES];
  size_t pool_lens[MOST_CERTIFICATES];
  size_t pool_count;
  /* How many of them, the first, the caller gave. */
  size_t chosen;
  struct {
    unsigned kind;
    unsigned char * der;
    size_t len;
    /* The earliest accepted document time-stamp over it; 0 for none. */
    int64_t proven;
  } proofs[GCERT_REVOCATION_ANSWERS_MAX];
  size_t proof_count;
  /* What is added now is under a time-stamp of this time; 0 for none. */
  int64_t proving;
  size_t from_file;
} Gathered;

static int64_t earlier_of(int64_t a, int64_t b) {
  return !a || (b && b < a) ? b : a;
}

static GPDF_Result add(
    Gathered * g, GPDF_EvidenceKind kind, const void * der, size_t len) {
  if (!der || !len) {
    return GPDF_OK;
  }
  const unsigned as = kind == GPDF_EVIDENCE_CRL ? GCERT_EVIDENCE_CRL
                                                : GCERT_EVIDENCE_OCSP;
  if (kind == GPDF_EVIDENCE_CERTIFICATE) {
    for (size_t i = 0; i < g->pool_count; i++) {
      if (g->pool_lens[i] == len && !memcmp(g->pool[i], der, len)) {
        return GPDF_OK;
      }
    }
    if (g->pool_count == MOST_CERTIFICATES) {
      return GPDF_ERR_LIMIT;
    }
  } else {
    for (size_t i = 0; i < g->proof_count; i++) {
      if (g->proofs[i].kind == as && g->proofs[i].len == len &&
          !memcmp(g->proofs[i].der, der, len)) {
        g->proofs[i].proven = earlier_of(g->proofs[i].proven, g->proving);
        return GPDF_OK;
      }
    }
    if (g->proof_count == GCERT_REVOCATION_ANSWERS_MAX) {
      return GPDF_ERR_LIMIT;
    }
  }
  unsigned char * copy = g->allocator->malloc_fn(g->allocator->ctx, len);
  if (!copy) {
    return GPDF_ERR_OOM;
  }
  memcpy(copy, der, len);
  if (kind == GPDF_EVIDENCE_CERTIFICATE) {
    g->pool[g->pool_count] = copy;
    g->pool_lens[g->pool_count++] = len;
  } else {
    g->proofs[g->proof_count].kind = as;
    g->proofs[g->proof_count].der = copy;
    g->proofs[g->proof_count].len = len;
    g->proofs[g->proof_count++].proven = g->proving;
  }
  return GPDF_OK;
}

static void gathered_free(Gathered * g) {
  for (size_t i = 0; i < g->pool_count; i++) {
    g->allocator->free_fn(g->allocator->ctx, (void *)g->pool[i]);
  }
  for (size_t i = 0; i < g->proof_count; i++) {
    g->allocator->free_fn(g->allocator->ctx, g->proofs[i].der);
  }
  g->allocator->free_fn(g->allocator->ctx, g);
}

static GPDF_Result add_from_file(
    Gathered * g, GPDF_EvidenceKind kind, const void * der, size_t len) {
  g->from_file += der && len;
  return add(g, kind, der, len);
}

/* One of the arrays of streams of the /DSS (ISO 32000-2, 12.8.4.3). */
static GPDF_Result from_array(Gathered * g, const GPDF_Object * dss,
    const char * key, GPDF_EvidenceKind kind) {
  const GPDF_Object * array = NULL;
  GPDF_Result result = gpdf_doc_entry_of(g->doc, dss, key, &array);
  for (size_t i = 0; result == GPDF_OK && i < gpdf_array_count(array); i++) {
    const GPDF_Object * stream = NULL;
    result = gpdf_doc_item(g->doc, array, i, &stream);
    if (result != GPDF_OK ||
        gpdf_object_type(stream) != GPDF_OBJECT_STREAM) {
      continue;
    }
    if (i == MOST_STREAMS) {
      return GPDF_ERR_LIMIT;
    }
    GPDF_Decoded decoded;
    const GPDF_Result read =
        gpdf_doc_stream_decode(g->doc, stream, &decoded);
    if (read == GPDF_OK) {
      result = add_from_file(g, kind, decoded.data, decoded.length);
      gpdf_decoded_clear(&decoded, g->doc->allocator);
    } else if (read == GPDF_ERR_OOM || read == GPDF_ERR_LIMIT) {
      result = read;
    }
  }
  return result;
}

static GPDF_Result from_dss(Gathered * g) {
  const GPDF_Object * catalog = NULL;
  const GPDF_Object * dss = NULL;
  GPDF_Result result = gpdf_doc_catalog(g->doc, &catalog);
  if (result == GPDF_OK) {
    result = gpdf_doc_entry_of(g->doc, catalog, "DSS", &dss);
  }
  if (result == GPDF_OK) {
    result = from_array(g, dss, "Certs", GPDF_EVIDENCE_CERTIFICATE);
  }
  if (result == GPDF_OK) {
    result = from_array(g, dss, "CRLs", GPDF_EVIDENCE_CRL);
  }
  if (result == GPDF_OK) {
    result = from_array(g, dss, "OCSPs", GPDF_EVIDENCE_OCSP);
  }
  return result;
}

/* What the signature's own message carries. */
static GPDF_Result from_message(Gathered * g, const GCERT_Cms * cms) {
  const GCERT_CmsSignedData * data = gcert_cms_signed_data(cms);
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && i < data->certificate_count; i++) {
    const GCERT_CmsCertificate * c = &data->certificates[i];
    if (c->kind == GCERT_CMS_CERTIFICATE) {
      result = add_from_file(
          g, GPDF_EVIDENCE_CERTIFICATE, c->encoding, c->encoding_len);
    }
  }
  for (size_t i = 0; result == GPDF_OK && i < data->revocation_count; i++) {
    const GCERT_CmsRevocation * r = &data->revocations[i];
    if (r->kind != GCERT_CMS_OTHER_REVOCATION) {
      result = add_from_file(g,
          r->kind == GCERT_CMS_CRL ? GPDF_EVIDENCE_CRL : GPDF_EVIDENCE_OCSP,
          r->value, r->value_len);
    }
  }
  /* Adobe's signed attribute, which holds the same. */
  size_t at = 0;
  GCERT_CmsRevocation item;
  while (result == GPDF_OK && data->signer_count == 1 &&
      gcert_cms_archived_revocation_next(&data->signers[0], &at, &item) ==
          GCERT_OK) {
    if (item.kind != GCERT_CMS_OTHER_REVOCATION) {
      result = add_from_file(g,
          item.kind == GCERT_CMS_CRL ? GPDF_EVIDENCE_CRL : GPDF_EVIDENCE_OCSP,
          item.value, item.value_len);
    }
  }
  return result;
}

/* The certificates of an `adbe.x509.rsa_sha1` signature's /Cert. */
static GPDF_Result from_cert_entry(
    Gathered * g, const GPDF_Object * signature) {
  const GPDF_Object * certificates = NULL;
  GPDF_Result result =
      gpdf_doc_entry_of(g->doc, signature, "Cert", &certificates);
  for (size_t i = 0;
      result == GPDF_OK && i < gpdf_array_count(certificates); i++) {
    const GPDF_Object * item = NULL;
    const uint8_t * der = NULL;
    size_t length = 0;
    result = gpdf_doc_item(g->doc, certificates, i, &item);
    if (result == GPDF_OK &&
        gpdf_object_string(item, &der, &length) == GPDF_OK) {
      result = add_from_file(g, GPDF_EVIDENCE_CERTIFICATE, der, length);
    }
  }
  return result;
}

/* The certificates and lists of the time-stamp over a signature, which its
 * authority's path is judged with. */
static GPDF_Result from_stamp(
    Gathered * g, const GCERT_Cms * cms, GCERT_Cms ** token) {
  const GCERT_CmsSignedData * data = gcert_cms_signed_data(cms);
  size_t cursor = 0;
  const GCERT_CmsAttribute * attribute = NULL;
  if (data->signer_count != 1 ||
      gcert_cms_signature_timestamp_next(
          &data->signers[0], &cursor, &attribute) != GCERT_OK ||
      !attribute || !attribute->value_count) {
    return GPDF_OK;
  }
  const GCERT_Result made = gcert_cms_parse(g->doc->allocator,
      attribute->values[0].encoding, attribute->values[0].encoding_len, 0,
      NULL, token);
  return made == GCERT_ERR_OOM ? GPDF_ERR_OOM
      : made == GCERT_OK       ? from_message(g, *token)
                               : GPDF_OK;
}

/* The path of `certificate`, and then whether any of it is revoked: now, at
 * GPDF_TrustOptions::time, where `at` is 0, and otherwise at `at`. */
static GPDF_Result judge(Gathered * g, const GPDF_TrustOptions * options,
    const unsigned char * certificate, size_t certificate_len, int64_t at,
    GPDF_TrustReport * out) {
  const GPDF_Allocator * allocator = g->allocator;
  GCERT_Limits limits;
  GCERT_Chain chain;
  gcert_limits_default(&limits);
  limits.max_chain_pool = MOST_CERTIFICATES;
  out->judged_at = at ? at : options->time;
  GCERT_Result made = gcert_chain_build(options->anchors, certificate,
      certificate_len, g->pool, g->pool_lens, g->pool_count, out->judged_at, 0,
      &limits, &chain);
  if (made == GCERT_ERR_OOM || made == GCERT_ERR_INVALID) {
    return made == GCERT_ERR_OOM ? GPDF_ERR_OOM : GPDF_ERR_INVALID;
  }
  if (made != GCERT_OK) {
    out->chain = chain.failure;
    out->trust = chain.failure == GCERT_CHAIN_EXPIRED ||
            chain.failure == GCERT_CHAIN_NOT_YET_VALID
        ? GPDF_TRUST_EXPIRED
        : GPDF_TRUST_UNTRUSTED;
    return GPDF_OK;
  }
  /* The path leaf first and the anchor last; the chain has the intermediates
   * from the anchor's side. */
  GCERT_X509 path[GCERT_X509_CHAIN_MAX + 2];
  size_t length = 0;
  const unsigned char * anchor = NULL;
  size_t anchor_len = 0;
  made = gcert_trust_get(
      options->anchors, chain.anchor, &anchor, &anchor_len);
  if (made == GCERT_OK) {
    made =
        gcert_x509_parse(certificate, certificate_len, &path[length++]);
  }
  for (size_t i = chain.mid_count; made == GCERT_OK && i > 0; i--) {
    const size_t mid = chain.mid[i - 1];
    made = gcert_x509_parse(g->pool[mid], g->pool_lens[mid], &path[length++]);
  }
  if (made == GCERT_OK) {
    made = gcert_x509_parse(anchor, anchor_len, &path[length++]);
  }
  if (made != GCERT_OK) {
    out->trust = GPDF_TRUST_UNTRUSTED;
    return GPDF_OK;
  }
  out->path_length = length;

  /* The file says nothing of which certificate a list or a response is for:
   * each is offered for every one that is checked. */
  GCERT_RevocationAnswer answers[GCERT_REVOCATION_ANSWERS_MAX];
  GCERT_RevocationEvidence travelling[GCERT_REVOCATION_ANSWERS_MAX];
  size_t count = 0;
  if (at) {
    for (size_t i = 0; i < g->proof_count; i++) {
      memset(&travelling[i], 0, sizeof travelling[i]);
      travelling[i].kind = g->proofs[i].kind;
      travelling[i].der = g->proofs[i].der;
      travelling[i].len = g->proofs[i].len;
      travelling[i].proven_at = g->proofs[i].proven;
    }
  }
  for (size_t position = 0; !at && position + 1 < length; position++) {
    for (size_t i = 0; i < g->proof_count; i++) {
      if (count == GCERT_REVOCATION_ANSWERS_MAX) {
        return GPDF_ERR_LIMIT;
      }
      memset(&answers[count], 0, sizeof answers[count]);
      answers[count].position = position;
      answers[count].kind = g->proofs[i].kind;
      answers[count].der = g->proofs[i].der;
      answers[count++].len = g->proofs[i].len;
    }
  }
  GCERT_RevocationCheck check;
  memset(&check, 0, sizeof check);
  check.path = path;
  check.path_len = length;
  check.fetched = count ? answers : NULL;
  check.fetched_count = count;
  check.at = at;
  if (at && g->proof_count) {
    check.evidence = travelling;
    check.evidence_count = g->proof_count;
  }
  check.policy = options->policy;
  /* A list's signer is looked for only among what the caller chose: what a
   * file carries must not decide who may say its certificates are good. */
  check.pool = g->chosen ? g->pool : NULL;
  check.pool_lens = g->chosen ? g->pool_lens : NULL;
  check.pool_count = g->chosen;
  check.limits = &limits;
  check.alloc = allocator;
  made = gcert_revocation_check_path(&check, options->time, &out->revocation);
  if (made != GCERT_OK) {
    return made == GCERT_ERR_OOM ? GPDF_ERR_OOM
        : made == GCERT_ERR_LIMIT ? GPDF_ERR_LIMIT
                                  : GPDF_ERR_INTERNAL;
  }
  switch (out->revocation->verdict) {
  case GCERT_PATH_CHECKED:
    out->trust = GPDF_TRUST_TRUSTED;
    break;
  case GCERT_PATH_UNCHECKED_SOFT:
    out->trust = GPDF_TRUST_TRUSTED;
    out->revocation_unchecked = true;
    break;
  case GCERT_PATH_REVOKED:
    out->trust = GPDF_TRUST_REVOKED;
    break;
  default:
    out->trust = GPDF_TRUST_UNKNOWN_REVOCATION;
    break;
  }
  return GPDF_OK;
}

/* ---- Document time-stamps ----------------------------------------------- */

/* A document time-stamp of the file (`ETSI.RFC3161`). */
typedef struct {
  uint64_t gap;     /* Where what it leaves out starts, */
  uint64_t covered; /* and where what it covers ends. */
  int64_t time;
  /* When it is proven to have been made by, where accepted; else 0. */
  int64_t proof;
  bool sound;       /* It verifies over what it says it covers. */
  unsigned char * certificate; /* Its authority's. */
  size_t certificate_len;
  GCERT_Cms * token;
} Stamp;

typedef struct {
  Stamp at[MOST_STAMPS]; /* The one that covers most first. */
  size_t count;
  bool unchecked; /* One was accepted with revocation unchecked. */
} Stamps;

/* The earliest accepted time-stamp over all the bytes before `end`; 0 for
 * none.  What ends where a time-stamp's gap starts, or before, is in what it
 * signed. */
static int64_t proof_of(const Stamps * stamps, uint64_t end) {
  int64_t proof = 0;
  for (size_t i = 0; i < stamps->count; i++) {
    if (end <= stamps->at[i].gap) {
      proof = earlier_of(proof, stamps->at[i].proof);
    }
  }
  return proof;
}

/* A time-stamp that claims a time after one that covers it was seen is not
 * believed; clocks are allowed to differ by the policy's skew. */
static bool claims_too_late(
    const GPDF_TrustOptions * options, int64_t time, int64_t proof) {
  const int64_t skew = options->policy && options->policy->clock_skew > 0
      ? options->policy->clock_skew
      : GCERT_REVOCATION_SKEW_DEFAULT;
  return proof && time > proof && time - proof > skew;
}

/* The message in a signature dictionary's /Contents; `*out` stays NULL where
 * there is none to read. */
static GPDF_Result message_of(
    GPDF_Doc * doc, const GPDF_Object * signature, GCERT_Cms ** out) {
  const GPDF_Object * contents = NULL;
  const uint8_t * message = NULL;
  size_t length = 0;
  GPDF_Result result =
      gpdf_doc_entry_of(doc, signature, "Contents", &contents);
  if (result == GPDF_OK &&
      gpdf_object_string(contents, &message, &length) == GPDF_OK) {
    if (gcert_cms_parse(doc->allocator, message, length,
            GCERT_CMS_ZERO_PADDED, NULL, out) == GCERT_ERR_OOM) {
      result = GPDF_ERR_OOM;
    }
  }
  return result;
}

/* Every document time-stamp but the signature asked about, sorted. */
static GPDF_Result find_stamps(
    Gathered * g, const GPDF_TrustOptions * options, size_t asked,
    Stamps * stamps) {
  GPDF_Doc * doc = g->doc;
  size_t count = 0;
  GPDF_Result result = gpdf_doc_signature_count(doc, &count);
  for (size_t i = 0; result == GPDF_OK && i < count; i++) {
    GPDF_Signature signature;
    GPDF_SignatureReport report;
    result = gpdf_doc_signature(doc, i, &signature);
    if (result != GPDF_OK || i == asked ||
        signature.format != GPDF_SIGNATURE_TIMESTAMP) {
      continue;
    }
    if (stamps->count == MOST_STAMPS) {
      return GPDF_ERR_LIMIT;
    }
    result = gpdf_doc_signature_verify(doc, i, &report);
    if (result != GPDF_OK) {
      break;
    }
    Stamp stamp;
    memset(&stamp, 0, sizeof stamp);
    stamp.sound = !report.problems &&
        report.integrity == GPDF_INTEGRITY_INTACT &&
        report.signature == GPDF_VERDICT_VERIFIES && !report.weaknesses &&
        report.stamped && !report.stamp_problems &&
        !report.stamp_weaknesses && report.certificate &&
        report.stamp_time > 0 && report.stamp_time <= options->time;
    if (stamp.sound) {
      stamp.gap = signature.byte_range[1];
      stamp.covered = report.covered;
      stamp.time = report.stamp_time;
      stamp.certificate = report.certificate;
      stamp.certificate_len = report.certificate_len;
      report.certificate = NULL;
      result = message_of(doc, signature.dictionary, &stamp.token);
      if (result == GPDF_OK && stamp.token) {
        result = from_message(g, stamp.token);
      }
    }
    gpdf_signature_report_clear(doc, &report);
    size_t at = stamps->count++;
    while (at && stamps->at[at - 1].covered < stamp.covered) {
      stamps->at[at] = stamps->at[at - 1];
      at--;
    }
    stamps->at[at] = stamp;
  }
  return result;
}

/* Mark what the /DSS held in the first `length` bytes of the file as existing
 * by `g->proving`.  A revision that cannot be read proves nothing of what was
 * in it. */
static GPDF_Result from_revision(
    Gathered * g, const GPDF_TrustOptions * options, uint64_t length) {
  GPDF_Doc * doc = g->doc;
  GPDF_Source * slice = NULL;
  GPDF_Doc * was = NULL;
  GPDF_LoadOptions load = {0};
  load.limits = &doc->limits;
  load.password = options->password;
  load.password_length = options->password_length;
  GPDF_Result result =
      gpdf_source_create_slice(g->allocator, doc->source, length, &slice);
  if (result == GPDF_OK) {
    result = gpdf_doc_load(g->allocator, slice, &load, &was);
  }
  if (result == GPDF_OK && !gpdf_doc_is_repaired(was)) {
    g->doc = was;
    result = from_dss(g);
    g->doc = doc;
  }
  gpdf_doc_free(was);
  gpdf_source_destroy(slice);
  return result == GPDF_ERR_OOM || result == GPDF_ERR_LIMIT ||
          result == GPDF_ERR_IO
      ? result
      : GPDF_OK;
}

/*
 * The chain of document time-stamps, from the outermost in: an authority that
 * no accepted time-stamp covers is judged at the caller's time, and each other
 * at the time of the earliest accepted one over it.  One accepted then proves
 * that what is under it existed: the evidence of the revision it signed, of
 * the signature asked about (`signature_cms` and `signature_stamp`, which end
 * at `end`) and of the time-stamps inside it.
 */
static GPDF_Result follow_stamps(Gathered * g,
    const GPDF_TrustOptions * options, Stamps * stamps,
    const GCERT_Cms * signature_cms, const GCERT_Cms * signature_stamp,
    uint64_t end) {
  GPDF_Result result = GPDF_OK;
  for (size_t i = 0; result == GPDF_OK && i < stamps->count; i++) {
    Stamp * stamp = &stamps->at[i];
    const int64_t at = proof_of(stamps, stamp->covered);
    if (!stamp->sound || claims_too_late(options, stamp->time, at)) {
      continue;
    }
    GPDF_TrustReport authority;
    memset(&authority, 0, sizeof authority);
    result = judge(g, options, stamp->certificate, stamp->certificate_len, at,
        &authority);
    if (result == GPDF_OK && authority.trust == GPDF_TRUST_TRUSTED) {
      stamp->proof = earlier_of(stamp->time, at);
      stamps->unchecked |= authority.revocation_unchecked;
      g->proving = stamp->proof;
      result = from_revision(g, options, stamp->covered);
      if (result == GPDF_OK && end && end <= stamp->gap) {
        if (signature_cms) {
          result = from_message(g, signature_cms);
        }
        if (result == GPDF_OK && signature_stamp) {
          result = from_message(g, signature_stamp);
        }
      }
      for (size_t k = i + 1; result == GPDF_OK && k < stamps->count; k++) {
        if (stamps->at[k].token && stamps->at[k].covered <= stamp->gap) {
          result = from_message(g, stamps->at[k].token);
        }
      }
      g->proving = 0;
    }
    gpdf_trust_report_clear(&authority);
  }
  return result;
}

static void stamps_clear(Stamps * stamps, const GPDF_Allocator * allocator) {
  for (size_t i = 0; i < stamps->count; i++) {
    allocator->free_fn(allocator->ctx, stamps->at[i].certificate);
    gcert_cms_free(stamps->at[i].token);
  }
  allocator->free_fn(allocator->ctx, stamps);
}

/* ---- Trust -------------------------------------------------------------- */

GPDF_Result gpdf_doc_signature_trust(GPDF_Doc * doc, size_t index,
    const GPDF_TrustOptions * options, GPDF_TrustReport * out) {
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!doc || !options || !out || !options->anchors ||
      (options->evidence_count && !options->evidence) ||
      (options->password_length && !options->password)) {
    return GPDF_ERR_INVALID;
  }
  GPDF_SignatureReport signer;
  GPDF_Signature signature;
  GPDF_Result result = gpdf_doc_signature(doc, index, &signature);
  if (result == GPDF_OK) {
    result = gpdf_doc_signature_verify(doc, index, &signer);
  }
  if (result != GPDF_OK || !signer.certificate) {
    if (result == GPDF_OK) {
      gpdf_signature_report_clear(doc, &signer);
    }
    return result;
  }
  const GPDF_Allocator * allocator = doc->allocator;
  Gathered * g = allocator->calloc_fn(allocator->ctx, 1, sizeof *g);
  Stamps * stamps = allocator->calloc_fn(allocator->ctx, 1, sizeof *stamps);
  GCERT_Cms * cms = NULL;
  GCERT_Cms * token = NULL;
  if (!g || !stamps) {
    result = GPDF_ERR_OOM;
  } else {
    g->doc = doc;
    g->allocator = allocator;
    for (size_t i = 0;
        result == GPDF_OK && i < options->evidence_count; i++) {
      const GPDF_Evidence * e = &options->evidence[i];
      result = add(g, e->kind, e->der, e->length);
    }
    g->chosen = g->pool_count;
    if (result == GPDF_OK) {
      result = from_dss(g);
    }
    if (result == GPDF_OK &&
        signature.format == GPDF_SIGNATURE_X509_RSA_SHA1) {
      result = from_cert_entry(g, signature.dictionary);
    } else if (result == GPDF_OK) {
      result = message_of(doc, signature.dictionary, &cms);
      if (result == GPDF_OK && cms) {
        result = from_message(g, cms);
      }
      if (result == GPDF_OK && cms && options->at_stamp) {
        result = from_stamp(g, cms, &token);
      }
    }
    const size_t from_file = g->from_file;
    /* Where what the signature signed, and its message, end. */
    const uint64_t end = signer.problems ? 0 : signer.covered;
    if (result == GPDF_OK && options->at_stamp) {
      result = find_stamps(g, options, index, stamps);
      if (result == GPDF_OK) {
        result = follow_stamps(g, options, stamps, cms, token, end);
      }
    }
    if (result == GPDF_OK) {
      out->from_file = from_file;
      /* A time-stamp says when only once its authority is trusted. */
      int64_t at = end ? proof_of(stamps, end) : 0;
      GPDF_Trust authority = GPDF_TRUST_NOT_CHECKED;
      bool unchecked = false;
      if (options->at_stamp &&
          signature.format != GPDF_SIGNATURE_TIMESTAMP && signer.stamped &&
          !signer.stamp_problems && !signer.stamp_weaknesses &&
          signer.stamp_certificate && signer.stamp_time > 0 &&
          signer.stamp_time <= options->time &&
          !claims_too_late(options, signer.stamp_time, at)) {
        GPDF_TrustReport stamp;
        memset(&stamp, 0, sizeof stamp);
        result = judge(g, options, signer.stamp_certificate,
            signer.stamp_certificate_len, at, &stamp);
        if (result == GPDF_OK) {
          authority = stamp.trust;
          if (authority == GPDF_TRUST_TRUSTED) {
            unchecked = stamp.revocation_unchecked;
            at = earlier_of(signer.stamp_time, at);
          }
        }
        gpdf_trust_report_clear(&stamp);
      }
      if (result == GPDF_OK) {
        result = judge(g, options, signer.certificate, signer.certificate_len,
            at, out);
      }
      if (result == GPDF_OK) {
        out->stamp_trust = authority;
        out->at_stamp = at != 0;
        out->revocation_unchecked |= at && (unchecked || stamps->unchecked);
        for (size_t i = 0; i < stamps->count; i++) {
          if (stamps->at[i].proof) {
            out->document_stamps++;
          } else {
            out->document_stamps_refused++;
          }
        }
      }
    }
  }
  if (g) {
    gathered_free(g);
  }
  if (stamps) {
    stamps_clear(stamps, allocator);
  }
  gcert_cms_free(token);
  gcert_cms_free(cms);
  gpdf_signature_report_clear(doc, &signer);
  if (result != GPDF_OK) {
    gpdf_trust_report_clear(out);
  }
  return result;
}

void gpdf_trust_report_clear(GPDF_TrustReport * report) {
  if (report) {
    gcert_revocation_result_free(report->revocation);
    memset(report, 0, sizeof *report);
  }
}
