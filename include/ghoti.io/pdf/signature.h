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
 * @file signature.h
 *
 * A document's signatures (ISO 32000-1 12.8), and its revisions.
 *
 * Verifying answers two questions, never folded into one: whether the bytes
 * the signature covers are the bytes that were signed, and whether the
 * signature verifies with the signer's certificate.  Two more are not answered
 * here: whether that certificate is to be trusted, and what later revisions of
 * the file did.  A signature that verifies and covers only part of the file
 * says nothing of the rest.
 */

#ifndef GHOTI_IO_GPDF_SIGNATURE_H
#define GHOTI_IO_GPDF_SIGNATURE_H

#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/object.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The `/SubFilter` of a signature. */
typedef enum GPDF_SignatureFormat {
  GPDF_SIGNATURE_OTHER = 0,     ///< None, or one not known.
  GPDF_SIGNATURE_PKCS7_DETACHED, ///< `adbe.pkcs7.detached`.
  GPDF_SIGNATURE_CADES,          ///< `ETSI.CAdES.detached`.
  GPDF_SIGNATURE_PKCS7_SHA1,     ///< `adbe.pkcs7.sha1`: weak.
  GPDF_SIGNATURE_X509_RSA_SHA1,  ///< `adbe.x509.rsa_sha1`: weak.
  GPDF_SIGNATURE_TIMESTAMP,      ///< `ETSI.RFC3161`, a document time-stamp.
  GPDF_SIGNATURE_FORMAT_COUNT
} GPDF_SignatureFormat;

/** A signature, as the file states it.  Nothing here is checked. */
typedef struct GPDF_Signature {
  size_t field;           ///< The field holding it, for ::gpdf_doc_field.
  const char * name;      ///< That field's whole name; NULL where it has none.
  const GPDF_Object * dictionary; ///< `/V`: `/Reason`, `/M` and the rest.
  GPDF_SignatureFormat format;    ///< `/SubFilter`.
  bool has_byte_range;            ///< Four whole numbers, none negative.
  uint64_t byte_range[4];         ///< Start and length, twice.
  /** What a certifying signature permits later (DocMDP): 1 nothing, 2 filling
   * forms and signing, 3 that and annotations; 0 where it certifies nothing. */
  int permits;
} GPDF_Signature;

/** Whether the covered bytes are the bytes that were signed. */
typedef enum GPDF_SignatureIntegrity {
  GPDF_INTEGRITY_NOT_CHECKABLE = 0, ///< The problem bits say why.
  GPDF_INTEGRITY_INTACT,  ///< Meaningful only with a signature that verifies.
  GPDF_INTEGRITY_ALTERED
} GPDF_SignatureIntegrity;

/** Whether the signature verifies with the signer's certificate. */
typedef enum GPDF_SignatureVerdict {
  GPDF_VERDICT_NOT_CHECKED = 0,
  GPDF_VERDICT_VERIFIES,
  GPDF_VERDICT_FAILS,
  GPDF_VERDICT_UNSUPPORTED ///< Says nothing about the signature.
} GPDF_SignatureVerdict;

/* Why a signature could not be checked, or is not to be accepted. */
/** `/ByteRange` is not two ranges within the file, the first from its start. */
#define GPDF_SIGNATURE_BYTE_RANGE UINT32_C(0x01)
/** What the ranges leave out is not exactly this signature's `/Contents`. */
#define GPDF_SIGNATURE_GAP UINT32_C(0x02)
/** `/Contents` is not the message the format says, padded with zeros. */
#define GPDF_SIGNATURE_MALFORMED UINT32_C(0x04)
/** Not exactly one signer, as a PDF signature has. */
#define GPDF_SIGNATURE_SIGNERS UINT32_C(0x08)
/** The file had to be repaired: where things are in it cannot be relied on. */
#define GPDF_SIGNATURE_REPAIRED UINT32_C(0x10)
/** A format or algorithm this does not verify. */
#define GPDF_SIGNATURE_UNSUPPORTED UINT32_C(0x20)
/** `adbe.x509.rsa_sha1` without a readable RSA certificate in `/Cert`. */
#define GPDF_SIGNATURE_CERTIFICATE UINT32_C(0x40)

/** What ::gpdf_doc_signature_verify found. */
typedef struct GPDF_SignatureReport {
  GPDF_SignatureIntegrity integrity;
  GPDF_SignatureVerdict signature;
  uint32_t problems;   ///< `GPDF_SIGNATURE_*` bits.
  /** `GCERT_CMS_PROBLEM_*` bits of certificate/cms.h, where a CMS message was
   * read. */
  uint32_t cms_problems;
  /** `GCERT_CMS_WEAK_*` bits: it verifies, and should not be relied on. */
  uint32_t weaknesses;
  uint64_t covered;    ///< Where the second range ends.
  bool whole_file;     ///< Nothing follows it but the end of the line.
  /** The signer's certificate in DER, the report's own; NULL where none was
   * chosen.  Trust is for gcert_chain_build() to answer. */
  unsigned char * certificate;
  size_t certificate_len;
  /** When the signer says it signed, seconds since 1970; it proves nothing. */
  bool has_claimed_time;
  int64_t claimed_time;
  /** A time-stamp was found: the signature's, or for
   * ::GPDF_SIGNATURE_TIMESTAMP the message itself.  Its authority's
   * certificate is still to be trusted, and `stamp_problems` still to be
   * zero, before `stamp_time` says anything. */
  bool stamped;
  int64_t stamp_time;        ///< The token's genTime, seconds since 1970.
  uint32_t stamp_problems;   ///< `GCERT_TSP_PROBLEM_*` of certificate/tsp.h.
  uint32_t stamp_weaknesses; ///< It rests on MD5 or SHA-1.
  /** The authority's certificate in DER, the report's own; NULL where none
   * was chosen, and for a document time-stamp, whose `certificate` it is. */
  unsigned char * stamp_certificate;
  size_t stamp_certificate_len;
} GPDF_SignatureReport;

/** How many signature fields hold a signature. */
GPDF_API GPDF_Result gpdf_doc_signature_count(GPDF_Doc * doc, size_t * out);

/** The `index`th of them, in the order of the fields. */
GPDF_API GPDF_Result gpdf_doc_signature(
    GPDF_Doc * doc, size_t index, GPDF_Signature * out);

/**
 * Check one.  ::GPDF_OK whenever the report was made, whatever it says;
 * release it with ::gpdf_signature_report_clear.
 */
GPDF_API GPDF_Result gpdf_doc_signature_verify(
    GPDF_Doc * doc, size_t index, GPDF_SignatureReport * out);

/** Release what a report of `doc` holds.  NULL is allowed. */
GPDF_API void gpdf_signature_report_clear(
    GPDF_Doc * doc, GPDF_SignatureReport * report);

/**
 * How many times the file was saved: the first writing and each update
 * appended to it.  0 where the file had to be repaired.
 */
GPDF_API GPDF_Result gpdf_doc_revision_count(GPDF_Doc * doc, size_t * out);

/**
 * The length of the file as of a revision, 0 the oldest: loading that many
 * bytes (::gpdf_source_create_slice) reads the document as it then was.
 */
GPDF_API GPDF_Result gpdf_doc_revision_length(
    GPDF_Doc * doc, size_t index, uint64_t * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_SIGNATURE_H
