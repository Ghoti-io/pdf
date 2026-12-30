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
 * @file sign.h
 *
 * Signing a document (ISO 32000-1 12.8).  The signed file is the loaded one,
 * byte for byte, with an update appended that holds the signature, so earlier
 * signatures still cover what they covered.
 *
 * gpdf_doc_sign() does it in one step, with a key or a function that signs.
 * Where the signature is made elsewhere and later, gpdf_doc_sign_prepare()
 * writes the file with room for it and says what is to be signed, and
 * gpdf_sign_complete() puts it in; the document need not stay open between.
 *
 * The library has no clock and reaches no network.  A time-stamp (RFC 3161)
 * comes from a function of the caller's, which takes the request to an
 * authority and brings the answer back: over a signature, or with
 * ::GPDF_SIGNATURE_TIMESTAMP over the whole document.  A document time-stamp
 * may be added after any certification.
 *
 * After any of these the document holds the changes the signature needed, with
 * no signature in them: free it, and load the signed file for anything more.
 */

#ifndef GHOTI_IO_GPDF_SIGN_H
#define GHOTI_IO_GPDF_SIGN_H

#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/page.h>
#include <ghoti.io/pdf/signature.h>
#include <ghoti.io/pdf/trust.h>

#include <ghoti.io/certificate/cms.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Take a TimeStampReq to a time-stamping authority and bring back its
 * TimeStampResp, both in DER (over HTTP, the types
 * `application/timestamp-query` and `application/timestamp-reply`).
 *
 * @param context The options' `timestamp_context`.
 * @param response Room for the answer.
 * @param capacity How much.
 * @param response_length Receives the answer's length.
 * @return ::GPDF_OK, or why there is no answer, which the signing call returns.
 */
typedef GPDF_Result (*GPDF_TimeStampFunction)(void * context,
    const uint8_t * request, size_t request_length, uint8_t * response,
    size_t capacity, size_t * response_length);

/** How to sign.  Zero it, then set what applies. */
typedef struct GPDF_SignOptions {
  /** ::GPDF_SIGNATURE_CADES (the default), ::GPDF_SIGNATURE_PKCS7_DETACHED,
   * or ::GPDF_SIGNATURE_TIMESTAMP: a document time-stamp, which needs
   * `timestamp` and takes no certificate, key, chain, certification, hash,
   * time or signer's entries. */
  GPDF_SignatureFormat format;
  const void * certificate; ///< The signer's, in DER.  Required.
  size_t certificate_len;
  /** The rest of its chain, to be carried in the signature. */
  const GCERT_CmsValue * chain;
  size_t chain_count;
  /** One of `key` and `sign`, for gpdf_doc_sign(); neither is used in two
   * steps. */
  const GCERT_Key * key;
  GCERT_CmsSignFunction sign;
  void * sign_context;
  uint32_t hash; ///< A `GSEC_RSA_SHA*` id, or 0 for the key's usual one.
  bool pss;      ///< RSASSA-PSS rather than PKCS #1 v1.5.
  /** The whole name of an unsigned signature field to sign, or of one to be
   * made; NULL for a new one named `Signature1` or the next that is free. */
  const char * field;
  /** Where a new field is put, from 0, and how large.  A rectangle of no size
   * makes an invisible signature.  An existing field stays where it is. */
  size_t page;
  GPDF_Rect rect;
  /** What a visible signature shows, a line each, in Helvetica: UTF-8, of
   * characters in WinAnsiEncoding.  Ignored where the field has no size. */
  const char * const * lines;
  size_t line_count;
  /* The signature dictionary's entries, each UTF-8 or NULL. */
  const char * name;     ///< `/Name`.
  const char * reason;   ///< `/Reason`.
  const char * location; ///< `/Location`.
  const char * contact;  ///< `/ContactInfo`.
  /** `/M`, and for ::GPDF_SIGNATURE_PKCS7_DETACHED the signed signing time,
   * in seconds since 1970; a claim, which proves nothing. */
  bool has_time;
  int64_t time;
  /** Certify (DocMDP): 1 no change after, 2 filling forms and signing, 3 that
   * and annotations; 0 not at all.  Only the first signature can.  Others may
   * then sign only fields the file already has, so add theirs (with
   * gpdf_doc_field_add()) before certifying. */
  int certify;
  /** Bytes kept for the signature; 0 for 16384 more than the certificates,
   * which holds any this can make with a key.  A time-stamping or
   * revocation-carrying service needs more. */
  size_t reserve;
  /** NULL for no time-stamp.  With a signature, its authority stamps the
   * signature (PAdES B-T).  The request is for SHA-256 with a random nonce and
   * the authority's certificate, and the token is checked against it. */
  GPDF_TimeStampFunction timestamp;
  void * timestamp_context; ///< Passed to it.
} GPDF_SignOptions;

/** Sign a document and give the signed file.  Free `*out` with the free_fn of
 * the allocator the document was loaded with.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for options that do not go together, a
 *   name that is not a free signature field, or `certify` on a signed
 *   document; ::GPDF_ERR_UNSUPPORTED for a document that cannot be appended to
 *   (repaired, or certified as permitting no change), a new field in a
 *   certified one, or a key or format this does not sign with; ::GPDF_ERR_MISMATCH for a key that is not the
 *   certificate's, or for a time-stamp that was refused or is not of what was
 *   asked; ::GPDF_ERR_LIMIT for a signature larger than `reserve`;
 *   ::GPDF_ERR_OOM; or what gpdf_doc_save() returns. */
GPDF_API GPDF_Result gpdf_doc_sign(GPDF_Doc * doc,
    const GPDF_SignOptions * options, uint8_t ** out, size_t * out_length);

/**
 * Put certificates, CRLs and OCSP responses into the document's `/DSS`, so
 * that a signature can be judged later from the file alone (PAdES B-LT).  What
 * it holds already is kept, and what is there is not added twice.  Save the
 * document by appending, which keeps its signatures good; a document
 * time-stamp signed after that dates the evidence too (B-LTA).
 *
 * The library fetches nothing: ::GPDF_TrustReport says what is missing.  What
 * is added is read and not judged.  Permitted at every certification level.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID, with nothing changed, for an item
 *   that is not what its kind says; ::GPDF_ERR_LIMIT for more than 4096
 *   items, those the document holds included; ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_doc_add_evidence(
    GPDF_Doc * doc, const GPDF_Evidence * evidence, size_t count);

/** A file with room for a signature, and what is to be signed. */
typedef struct GPDF_PreparedSignature {
  uint8_t * file;
  size_t length;
  size_t contents;        ///< Where the room is, for gpdf_sign_complete().
  size_t contents_length; ///< And how long.
  /** The signed attributes: what an Ed25519, ML-DSA or SLH-DSA signer signs. */
  uint8_t * attributes;
  size_t attributes_length;
  /** Their digest: what an RSA or ECDSA signer signs. */
  uint8_t digest[64];
  size_t digest_length;
} GPDF_PreparedSignature;

/** The first of two steps, not for a document time-stamp.  A signature's
 * time-stamp is asked for in the second.  Clear the result with
 * gpdf_prepared_signature_clear().  Returns as gpdf_doc_sign(). */
GPDF_API GPDF_Result gpdf_doc_sign_prepare(GPDF_Doc * doc,
    const GPDF_SignOptions * options, GPDF_PreparedSignature * out);

/** Release what a prepared signature of `doc` holds.  NULL is allowed. */
GPDF_API void gpdf_prepared_signature_clear(
    GPDF_Doc * doc, GPDF_PreparedSignature * prepared);

/**
 * The second step: write the signature into a prepared file, in place.
 *
 * @param allocator NULL for the default.
 * @param options Those the file was prepared with.
 * @param file The prepared file.
 * @param length Its length.
 * @param contents GPDF_PreparedSignature `contents`.
 * @param contents_length GPDF_PreparedSignature `contents_length`.
 * @param signature The signature over what was to be signed: for ECDSA the
 *   DER ECDSA-Sig-Value.
 * @param signature_length Its length.
 * @return ::GPDF_OK; ::GPDF_ERR_MISMATCH when the signature does not verify
 *   over this file with these options; ::GPDF_ERR_INVALID; or as
 *   gpdf_doc_sign().  The file is unchanged unless ::GPDF_OK.
 */
GPDF_API GPDF_Result gpdf_sign_complete(const GPDF_Allocator * allocator,
    const GPDF_SignOptions * options, uint8_t * file, size_t length,
    size_t contents, size_t contents_length, const void * signature,
    size_t signature_length);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_SIGN_H
