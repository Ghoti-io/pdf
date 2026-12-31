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
 * @file trust.h
 *
 * Whether the certificate a signature was made with is to be trusted: a path
 * from it to one of the caller's anchors (RFC 5280), and evidence that none of
 * the path was revoked.  signature.h answers whether the signature is sound;
 * the two are separate answers.
 *
 * Nothing is fetched and no clock is read.  The caller gives the time, the
 * anchors and what evidence it has; certificates, CRLs and OCSP responses the
 * file carries, in its signature or its `/DSS`, are offered to the same checks
 * and believed no further than their own signatures.  The report lists what
 * would have to be fetched.
 *
 * A certificate the file carries may be on the path, and never stands as the
 * signer of a revocation list: a CRL issuer other than the certificate's own
 * issuer (an indirect CRL, or a CA's separate key for lists) is found only
 * among the certificates the caller gives as evidence.
 *
 * Anchors are certification authorities.  A signer's own certificate among
 * them does not make it trusted, as gcert_chain_build() has it.
 *
 * The time judged at is the caller's.  With GPDF_TrustOptions::at_stamp, a
 * signature that carries a time-stamp is judged as of the time-stamp instead,
 * once the stamping authority is itself trusted at the caller's time: was the
 * signer's path valid then, and was none of it revoked by then?  A
 * certificate that has lapsed or been revoked since does not unmake the
 * signature.  The evidence is what the caller and the file hold.
 *
 * Document time-stamps (`ETSI.RFC3161`) then count too (PAdES B-LTA).  One
 * that verifies over the bytes it covers, and whose authority is trusted,
 * proves that those bytes existed at its time: a signature wholly among them
 * is judged no later than that, and the evidence the file held among them is
 * known to be that old, so that it still counts once the authority that
 * issued it has lapsed.  An authority whose time-stamp no accepted one covers
 * is judged at the caller's time; each other is judged at the time of the
 * earliest accepted one over it.  A time-stamp that fails, is weak, is not
 * trusted, or claims a time after one over it proves nothing, and the others
 * are followed without it.  Without such proof the certification authorities
 * have still to be in force at the caller's time.
 */

#ifndef GHOTI_IO_GPDF_TRUST_H
#define GHOTI_IO_GPDF_TRUST_H

#include <ghoti.io/certificate/chain.h>
#include <ghoti.io/certificate/revocation.h>
#include <ghoti.io/certificate/trust.h>
#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Whether the signer's certificate is trusted. */
typedef enum GPDF_Trust {
  GPDF_TRUST_NOT_CHECKED = 0, ///< There is no certificate to ask about.
  GPDF_TRUST_TRUSTED,         ///< A path to an anchor, none of it revoked.
  GPDF_TRUST_UNTRUSTED,       ///< No acceptable path to an anchor.
  GPDF_TRUST_EXPIRED,         ///< A path only at some other time.
  GPDF_TRUST_REVOKED,         ///< A certificate of the path is revoked.
  /** A path, and no usable evidence that all of it is unrevoked. */
  GPDF_TRUST_UNKNOWN_REVOCATION
} GPDF_Trust;

/** What a piece of evidence is. */
typedef enum GPDF_EvidenceKind {
  GPDF_EVIDENCE_CERTIFICATE = 0, ///< A certificate a path may run through.
  GPDF_EVIDENCE_CRL,             ///< A CertificateList.
  GPDF_EVIDENCE_OCSP             ///< An OCSPResponse.
} GPDF_EvidenceKind;

/** One piece of evidence, in DER. */
typedef struct GPDF_Evidence {
  GPDF_EvidenceKind kind;
  const void * der;
  size_t length;
} GPDF_Evidence;

/** What trust is judged against. */
typedef struct GPDF_TrustOptions {
  const GCERT_TrustStore * anchors; ///< Required.
  int64_t time;                     ///< To judge at, seconds since 1970.
  const GPDF_Evidence * evidence;   ///< What the caller holds or fetched.
  size_t evidence_count;
  /** NULL for the defaults, under which missing evidence is not trust. */
  const GCERT_RevocationPolicy * policy;
  /** Judge a signature as of its time-stamp, and follow the document
   * time-stamps. */
  bool at_stamp;
  /** The password the document was loaded with, where it has one: with
   * `at_stamp` the file is read again as each time-stamp saw it.  Without it
   * an encrypted file's evidence is not proven old. */
  const char * password;
  size_t password_length;
} GPDF_TrustOptions;

/** What ::gpdf_doc_signature_trust found. */
typedef struct GPDF_TrustReport {
  GPDF_Trust trust;
  /** Why there is no path, where there is none. */
  GCERT_ChainFailure chain;
  /** Trusted only because the policy fails soft. */
  bool revocation_unchecked;
  /** What the revocation check found for each certificate of the path, leaf
   * first, and in its targets what there is to fetch; NULL without a path.
   * The report's own. */
  GCERT_RevocationResult * revocation;
  size_t path_length; ///< Certificates in the path, the anchor among them.
  size_t from_file;   ///< Pieces of evidence the file carries.
  /** The instant the signer's path was judged at: the time-stamp's where
   * `at_stamp` is set, and otherwise the caller's. */
  int64_t judged_at;
  bool at_stamp;
  /** What was made of the stamping authority, where GPDF_TrustOptions asked
   * and there is a sound time-stamp to ask about; otherwise
   * ::GPDF_TRUST_NOT_CHECKED.  This is the time-stamp within the signature;
   * document time-stamps are counted below. */
  GPDF_Trust stamp_trust;
  /** Where GPDF_TrustOptions::at_stamp asked: the file's other document
   * time-stamps that were accepted as proof of what they cover, and those
   * that were not. */
  size_t document_stamps;
  size_t document_stamps_refused;
} GPDF_TrustReport;

/**
 * Judge the trust in one signature's certificate, the `index`th as
 * signature.h numbers them.  ::GPDF_OK whenever the report was made, whatever
 * it says; release it with ::gpdf_trust_report_clear.
 *
 * @return ::GPDF_ERR_LIMIT for more certificates or evidence than one check
 *   takes (128 certificates, 256 pairs of evidence and certificate), or more
 *   than 32 document time-stamps with `at_stamp`.
 */
GPDF_API GPDF_Result gpdf_doc_signature_trust(GPDF_Doc * doc, size_t index,
    const GPDF_TrustOptions * options, GPDF_TrustReport * out);

/** Release what a report holds.  NULL is allowed. */
GPDF_API void gpdf_trust_report_clear(GPDF_TrustReport * report);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_TRUST_H
