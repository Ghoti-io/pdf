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
 * The public-key security handler's algorithms (ISO 32000-1, 7.6.4).  The
 * key of an AES-256 file is made with SHA-256 as ISO 32000-2 has it, whose
 * text this was not written from: it is what other implementations do.
 */

#include "pubsec.h"

#include "../object/internal.h"

#include <ghoti.io/certificate/envelope.h>
#include <ghoti.io/certificate/x509.h>
#include <ghoti.io/security/secret.h>
#include <ghoti.io/security/sha1.h>
#include <ghoti.io/security/sha256.h>

#include <string.h>

static GPDF_Result from_certificate(GCERT_Result result) {
  switch (result) {
  case GCERT_OK:
    return GPDF_OK;
  case GCERT_ERR_OOM:
    return GPDF_ERR_OOM;
  case GCERT_ERR_LIMIT:
    return GPDF_ERR_LIMIT;
  case GCERT_ERR_IO:
    return GPDF_ERR_IO;
  case GCERT_ERR_UNSUPPORTED:
    return GPDF_ERR_UNSUPPORTED;
  default:
    return GPDF_ERR_MISMATCH;
  }
}

GPDF_Result gpdf_pubsec_open(const GPDF_Allocator * allocator,
    const void * cms, size_t length, const GPDF_Credential * credential,
    uint8_t plain[GPDF_PUBSEC_PLAIN], bool * weak) {
  GCERT_CmsEnvelope * envelope = NULL;
  GCERT_CmsDecryptInput input;
  unsigned char * out = NULL;
  size_t out_length = 0;
  GPDF_Result result;

  /* Writers pad the string that holds the message. */
  result = from_certificate(gcert_cms_envelope_parse(
      allocator, cms, length, GCERT_CMS_ZERO_PADDED, NULL, &envelope));
  if (result != GPDF_OK) {
    return result;
  }
  memset(&input, 0, sizeof input);
  input.key = credential->key;
  input.private_key = credential->private_key;
  input.private_key_len = credential->private_key_length;
  input.certificate = credential->certificate;
  input.certificate_len = credential->certificate_length;
  result = from_certificate(gcert_cms_decrypt(
      allocator, envelope, GCERT_CMS_ANY_RECIPIENT, &input, &out, &out_length));
  /* A wrong key can decrypt to something: only this length is taken. */
  if (result == GPDF_OK && out_length != GPDF_PUBSEC_PLAIN) {
    result = GPDF_ERR_MISMATCH;
  }
  if (result == GPDF_OK) {
    memcpy(plain, out, GPDF_PUBSEC_PLAIN);
    *weak = (gcert_cms_enveloped_data(envelope)->weaknesses &
                GCERT_CMS_ENVELOPE_WEAK_CIPHER) != 0;
  }
  if (out) {
    gsec_wipe(out, out_length);
    gcert_cms_encoding_free(allocator, out);
  }
  gcert_cms_envelope_free(envelope);
  return result;
}

/* Whether a certificate's key is rsaEncryption, the one kind PKCS #1 v1.5 is
 * asked of: its identifier is near the start of the SubjectPublicKeyInfo. */
static bool rsa_key(const void * certificate, size_t length) {
  static const uint8_t RSA[11] = {
      0x06, 0x09, 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01};
  GCERT_X509 cert;
  size_t i;

  if (gcert_x509_parse(certificate, length, &cert) != GCERT_OK) {
    return false; /* gcert_cms_encrypt() says what is wrong with it. */
  }
  for (i = 0; i < 8 && i + sizeof RSA <= cert.spki_len; i++) {
    if (!memcmp(cert.spki + i, RSA, sizeof RSA)) {
      return true;
    }
  }
  return false;
}

GPDF_Result gpdf_pubsec_seal(const GPDF_Allocator * allocator,
    const GPDF_Recipient * const * recipients, size_t count, bool oaep,
    const uint8_t plain[GPDF_PUBSEC_PLAIN], GPDF_Arena * arena,
    const GPDF_Object ** out) {
  GCERT_CmsNewEnvelope envelope;
  GCERT_CmsNewRecipient * to =
      allocator->calloc_fn(allocator->ctx, count, sizeof *to);
  unsigned char * made = NULL;
  size_t length = 0;
  GCERT_Result result;
  size_t i;

  if (!to) {
    return GPDF_ERR_OOM;
  }
  for (i = 0; i < count; i++) {
    to[i].certificate = recipients[i]->certificate;
    to[i].certificate_len = recipients[i]->certificate_length;
    to[i].flags =
        !oaep && rsa_key(to[i].certificate, to[i].certificate_len)
        ? GCERT_CMS_ENCRYPT_PKCS1_V15
        : 0;
  }
  memset(&envelope, 0, sizeof envelope);
  envelope.content = plain;
  envelope.content_len = GPDF_PUBSEC_PLAIN;
  envelope.cipher = GCERT_CMS_AES_256_CBC;
  envelope.recipients = to;
  envelope.recipient_count = count;
  result = gcert_cms_encrypt(allocator, &envelope, &made, &length);
  allocator->free_fn(allocator->ctx, to);
  if (result == GCERT_OK) {
    GPDF_Result kept = gpdf_object_new_string(arena, made, length, out);
    gcert_cms_encoding_free(allocator, made);
    return kept;
  }
  /* A certificate that cannot be read is the caller's argument. */
  return result == GCERT_ERR_CORRUPT || result == GCERT_ERR_INVALID
      ? GPDF_ERR_INVALID
      : from_certificate(result);
}

GPDF_Result gpdf_pubsec_key(unsigned version, size_t key_length,
    bool encrypt_metadata, const uint8_t seed[20],
    const GPDF_Object * const * messages, size_t count, uint8_t key[32]) {
  static const uint8_t ALL[4] = {0xFF, 0xFF, 0xFF, 0xFF};
  bool plain_metadata = version >= 4 && !encrypt_metadata;
  uint8_t digest[GSEC_SHA256_DIGEST_LEN] = {0};
  GSEC_Result result;
  size_t i;

  if (version < 5) {
    GSEC_Sha1 sha;
    result = gsec_sha1_init(&sha);
    if (result == GSEC_OK) {
      result = gsec_sha1_update(&sha, seed, 20);
    }
    for (i = 0; result == GSEC_OK && i < count; i++) {
      result = gsec_sha1_update(&sha, messages[i]->as.text.bytes,
          messages[i]->as.text.length);
    }
    if (result == GSEC_OK && plain_metadata) {
      result = gsec_sha1_update(&sha, ALL, sizeof ALL);
    }
    if (result == GSEC_OK) {
      result = gsec_sha1_final(&sha, digest);
    }
  } else {
    GSEC_Sha256 sha;
    result = gsec_sha256_init(&sha);
    if (result == GSEC_OK) {
      result = gsec_sha256_update(&sha, seed, 20);
    }
    for (i = 0; result == GSEC_OK && i < count; i++) {
      result = gsec_sha256_update(&sha, messages[i]->as.text.bytes,
          messages[i]->as.text.length);
    }
    if (result == GSEC_OK && plain_metadata) {
      result = gsec_sha256_update(&sha, ALL, sizeof ALL);
    }
    if (result == GSEC_OK) {
      result = gsec_sha256_final(&sha, digest);
    }
  }
  if (result == GSEC_OK) {
    memcpy(key, digest, key_length);
  }
  gsec_wipe(digest, sizeof digest);
  return result == GSEC_OK ? GPDF_OK : GPDF_ERR_INTERNAL;
}
