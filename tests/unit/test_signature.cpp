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
 * Signatures made by other implementations (tools/signatures/make.py), and
 * what an attacker makes of them.
 */

#include "../files.hpp"

#include <ghoti.io/pdf/signature.h>
#include <ghoti.io/pdf/trust.h>
#include <ghoti.io/pdf/changes.h>
#include <ghoti.io/pdf/save.h>
#include <ghoti.io/pdf/sign.h>

#include <ghoti.io/certificate/cms.h>
#include <ghoti.io/certificate/x509.h>

#include <gtest/gtest.h>

#include <fstream>
#include <vector>
#include <sstream>

using namespace files;

namespace {

string sample(const string & name) {
  std::ifstream in("tests/data/signatures/" + name + ".pdf", std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  EXPECT_FALSE(out.str().empty()) << name;
  return out.str();
}

/* A loaded document and the bytes it borrows. */
struct SignedFile {
  string bytes;
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;

  explicit SignedFile(const string & b) : bytes(b) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    EXPECT_EQ(gpdf_doc_load(nullptr, source, nullptr, &doc), GPDF_OK);
  }
  ~SignedFile() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }

  size_t signatures() {
    size_t count = 99;
    EXPECT_EQ(gpdf_doc_signature_count(doc, &count), GPDF_OK);
    return count;
  }
  size_t revisions() {
    size_t count = 99;
    EXPECT_EQ(gpdf_doc_revision_count(doc, &count), GPDF_OK);
    return count;
  }
  GPDF_Signature signature(size_t index) {
    GPDF_Signature s = {};
    EXPECT_EQ(gpdf_doc_signature(doc, index, &s), GPDF_OK);
    return s;
  }
};

struct Verified {
  GPDF_SignatureReport r = {};
  GPDF_Doc * doc;
  Verified(SignedFile & loaded, size_t index = 0) : doc(loaded.doc) {
    EXPECT_EQ(gpdf_doc_signature_verify(doc, index, &r), GPDF_OK);
  }
  ~Verified() {
    gpdf_signature_report_clear(doc, &r);
  }
};

string replaced(string s, const string & what, const string & with) {
  const size_t at = s.find(what);
  EXPECT_NE(at, string::npos) << what;
  return at == string::npos ? s : s.replace(at, what.size(), with);
}

struct Kind {
  const char * name;
  GPDF_SignatureFormat format;
};

const Kind KINDS[] = {
    {"pkcs7-rsa", GPDF_SIGNATURE_PKCS7_DETACHED},
    {"cades-ecdsa-certified", GPDF_SIGNATURE_CADES},
    {"pkcs7-sha1", GPDF_SIGNATURE_PKCS7_SHA1},
    {"x509-rsa-sha1", GPDF_SIGNATURE_X509_RSA_SHA1},
};

} // namespace

TEST(Signature, EachFormAnotherImplementationMadeIsIntactAndVerifies) {
  for (const Kind & kind : KINDS) {
    SCOPED_TRACE(kind.name);
    SignedFile file(sample(kind.name));
    ASSERT_EQ(file.signatures(), 1u);
    EXPECT_EQ(file.signature(0).format, kind.format);
    Verified v(file);
    EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_INTACT);
    EXPECT_EQ(v.r.signature, GPDF_VERDICT_VERIFIES);
    EXPECT_EQ(v.r.problems, 0u);
    EXPECT_EQ(v.r.cms_problems, 0u);
    EXPECT_TRUE(v.r.whole_file);
    EXPECT_EQ(v.r.covered, file.bytes.size());
    EXPECT_GT(v.r.certificate_len, 100u);
    const bool sha1 = kind.format == GPDF_SIGNATURE_PKCS7_SHA1 ||
        kind.format == GPDF_SIGNATURE_X509_RSA_SHA1;
    EXPECT_EQ((v.r.weaknesses & GCERT_CMS_WEAK_DIGEST) != 0, sha1);
  }
}

TEST(Signature, WhatItSaysOfItself) {
  SignedFile plain(sample("pkcs7-rsa"));
  GPDF_Signature s = plain.signature(0);
  EXPECT_STREQ(s.name, "First");
  EXPECT_EQ(s.permits, 0);
  ASSERT_TRUE(s.has_byte_range);
  EXPECT_EQ(s.byte_range[1], 678u);
  EXPECT_EQ(s.byte_range[2], 5138u);
  Verified v(plain);
  EXPECT_TRUE(v.r.has_claimed_time);
  EXPECT_GT(v.r.claimed_time, 1700000000);

  SignedFile certified(sample("cades-ecdsa-certified"));
  EXPECT_EQ(certified.signature(0).permits, 2);

  SignedFile none(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}));
  EXPECT_EQ(none.signatures(), 0u);
  GPDF_Signature out;
  EXPECT_EQ(gpdf_doc_signature(none.doc, 0, &out), GPDF_ERR_INVALID);
}

TEST(Signature, ALaterSaveLeavesTheEarlierSignatureCoveringLess) {
  SignedFile two(sample("two-signatures"));
  ASSERT_EQ(two.signatures(), 2u);
  for (size_t i = 0; i < 2; i++) {
    Verified v(two, i);
    EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_INTACT) << i;
    EXPECT_EQ(v.r.signature, GPDF_VERDICT_VERIFIES) << i;
    EXPECT_EQ(v.r.whole_file, i == 1) << i;
  }

  ASSERT_EQ(two.revisions(), 3u);
  uint64_t lengths[3];
  for (size_t i = 0; i < 3; i++) {
    ASSERT_EQ(gpdf_doc_revision_length(two.doc, i, &lengths[i]), GPDF_OK);
  }
  EXPECT_EQ(lengths[2], two.bytes.size());
  EXPECT_EQ(gpdf_doc_revision_length(two.doc, 3, &lengths[0]),
      GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_doc_revision_length(two.doc, 0, &lengths[0]), GPDF_OK);

  /* The file as it was: one signature fewer each step back. */
  for (size_t i = 0; i < 3; i++) {
    GPDF_Source * slice = nullptr;
    GPDF_Doc * then = nullptr;
    ASSERT_EQ(gpdf_source_create_slice(
                  nullptr, two.source, lengths[i], &slice),
        GPDF_OK);
    ASSERT_EQ(gpdf_doc_load(nullptr, slice, nullptr, &then), GPDF_OK);
    size_t count = 99;
    EXPECT_EQ(gpdf_doc_signature_count(then, &count), GPDF_OK);
    EXPECT_EQ(count, i);
    EXPECT_FALSE(gpdf_doc_is_repaired(then));
    gpdf_doc_free(then);
    gpdf_source_destroy(slice);
  }
}

TEST(Signature, ASliceIsNoLongerThanItsSource) {
  SignedFile one(sample("pkcs7-rsa"));
  GPDF_Source * slice = nullptr;
  EXPECT_EQ(gpdf_source_create_slice(
                nullptr, one.source, one.bytes.size() + 1, &slice),
      GPDF_ERR_INVALID);
}

TEST(Signature, AChangedByteIsAltered) {
  for (const Kind & kind : KINDS) {
    SCOPED_TRACE(kind.name);
    SignedFile file(replaced(sample(kind.name), "200 100", "200 101"));
    Verified v(file);
    EXPECT_NE(v.r.integrity, GPDF_INTEGRITY_INTACT);
    /* The bare RSA form cannot tell the two apart. */
    if (kind.format == GPDF_SIGNATURE_X509_RSA_SHA1) {
      EXPECT_EQ(v.r.signature, GPDF_VERDICT_FAILS);
    } else {
      EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_ALTERED);
      EXPECT_EQ(v.r.signature, GPDF_VERDICT_VERIFIES);
    }
  }
}

TEST(Signature, BytesAfterTheSignedOnesAreSeen) {
  SignedFile file(sample("pkcs7-rsa") + "% added\n");
  Verified v(file);
  EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_INTACT);
  EXPECT_FALSE(v.r.whole_file);
  EXPECT_LT(v.r.covered, file.bytes.size());
}

TEST(Signature, MoreThanOneLineEndAfterTheSignedBytesIsMore) {
  SignedFile one(sample("pkcs7-rsa") + "\n");
  EXPECT_TRUE(Verified(one).r.whole_file);
  SignedFile three(sample("pkcs7-rsa") + "\n\n\n");
  EXPECT_FALSE(Verified(three).r.whole_file);
}

TEST(Signature, WhatACertificationPermitsIsWhatItSays) {
  for (int level = 1; level <= 3; level++) {
    const string with = "/P " + std::to_string(level);
    SignedFile file(replaced(sample("cades-ecdsa-certified"), "/P 2", with));
    EXPECT_EQ(file.signature(0).permits, level);
  }
}

TEST(Signature, AHybridFilesTwoSectionsAreOneRevision) {
  /* A table, and beside it a cross-reference stream it names. */
  string bytes = "%PDF-1.7\n";
  const size_t catalog = bytes.size();
  bytes += "1 0 obj\n<</Type /Catalog /Pages 2 0 R>>\nendobj\n";
  const size_t pages = bytes.size();
  bytes += "2 0 obj\n<</Type /Pages /Kids [] /Count 0>>\nendobj\n";
  const size_t hidden = bytes.size();
  bytes += "3 0 obj\n<</Type /XRef /Size 4 /Root 1 0 R /W [1 2 1] "
           "/Index [3 0] /Length 0>>\nstream\n\nendstream\nendobj\n";
  const size_t table = bytes.size();
  char tail[300];
  snprintf(tail, sizeof tail,
      "xref\n0 3\n0000000000 65535 f \n%010zu 00000 n \n%010zu 00000 n \n"
      "trailer\n<</Size 4 /Root 1 0 R /XRefStm %zu>>\nstartxref\n%zu\n"
      "%%%%EOF\n",
      catalog, pages, hidden, table);
  SignedFile file(bytes + tail);
  EXPECT_FALSE(gpdf_doc_is_repaired(file.doc));
  EXPECT_EQ(file.revisions(), 1u);
}

TEST(Signature, ByteRangesThatLeaveOutMoreOrOtherThanContentsAreRefused) {
  const string good = sample("pkcs7-rsa");
  const string range = "[0 678 5138 597]";
  const struct {
    const char * range;
    uint32_t problem;
  } attacks[] = {
      {"[1 677 5138 597]", GPDF_SIGNATURE_BYTE_RANGE}, /* Not the start. */
      {"[0 678 5138 999]", GPDF_SIGNATURE_BYTE_RANGE}, /* Past the end. */
      {"[0 5138 678 597]", GPDF_SIGNATURE_BYTE_RANGE}, /* Backwards. */
      {"[0 678 5138 5.7]", GPDF_SIGNATURE_BYTE_RANGE}, /* Not whole. */
      {"[0 678 5138]    ", GPDF_SIGNATURE_BYTE_RANGE}, /* Three. */
      {"[0 678 5139 596]", GPDF_SIGNATURE_GAP},        /* One byte more. */
      {"[0 677 5138 597]", GPDF_SIGNATURE_GAP},
      {"[0 400 5138 597]", GPDF_SIGNATURE_GAP}, /* Much more. */
      {"[0 100 200  100]", GPDF_SIGNATURE_GAP}, /* Elsewhere. */
  };
  for (const auto & attack : attacks) {
    SCOPED_TRACE(attack.range);
    SignedFile file(replaced(good, range, attack.range));
    Verified v(file);
    EXPECT_EQ(v.r.problems, attack.problem);
    EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_NOT_CHECKABLE);
    EXPECT_EQ(v.r.signature, GPDF_VERDICT_NOT_CHECKED);
  }
}

TEST(Signature, TheGapHasToBeInTheObjectTheFieldHolds) {
  /* An update gives the field a value written elsewhere, whose ranges leave
   * out the first signature's `/Contents`: it is not this value's. */
  const string good = sample("pkcs7-rsa");
  SignedFile first(good);
  const GPDF_Signature s = first.signature(0);
  GPDF_Field field;
  ASSERT_EQ(gpdf_doc_field(first.doc, s.field, &field), GPDF_OK);

  char forged[200];
  snprintf(forged, sizeof forged,
      "%u 0 obj\n<</T (First) /FT /Sig /V <</SubFilter "
      "/adbe.pkcs7.detached /ByteRange [0 678 5138 597] /Contents <30>>>>>"
      "\nendobj\n",
      field.ref.number);
  string updated = good;
  const size_t at = updated.size();
  updated += forged;
  const size_t table = updated.size();
  const size_t last = good.rfind("startxref");
  const long previous = strtol(good.c_str() + last + 9, nullptr, 10);
  char tail[300];
  snprintf(tail, sizeof tail,
      "xref\n%u 1\n%010zu 00000 n \ntrailer\n<</Size 99 /Root %u 0 R "
      "/Prev %ld>>\nstartxref\n%zu\n%%%%EOF\n",
      field.ref.number, at, 1u, previous, table);
  SignedFile file(updated + tail);
  if (file.signatures() == 1) {
    Verified v(file);
    EXPECT_EQ(v.r.problems & GPDF_SIGNATURE_GAP, GPDF_SIGNATURE_GAP);
    EXPECT_NE(v.r.integrity, GPDF_INTEGRITY_INTACT);
  } else {
    ADD_FAILURE() << "the forged field was not read";
  }
}

TEST(Signature, ContentsThatAreNoMessageAreMalformed) {
  string bytes = sample("pkcs7-rsa");
  for (size_t i = 679; i < 5137; i++) {
    bytes[i] = '0';
  }
  SignedFile file(bytes);
  Verified v(file);
  EXPECT_EQ(v.r.problems, GPDF_SIGNATURE_MALFORMED);
  EXPECT_EQ(v.r.signature, GPDF_VERDICT_NOT_CHECKED);
}

TEST(Signature, ASignatureValueThatWasChangedFails) {
  string bytes = sample("pkcs7-rsa");
  /* The signature is the message's last part, before the padding. */
  size_t end = 5137;
  while (bytes[end - 1] == '0') {
    end--;
  }
  bytes[end - 20] = bytes[end - 20] == '1' ? '2' : '1';
  SignedFile file(bytes);
  Verified v(file);
  EXPECT_EQ(v.r.signature, GPDF_VERDICT_FAILS);
  EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_INTACT);
}

TEST(Signature, ARepairedFileIsNotCheckable) {
  string bytes = sample("pkcs7-rsa");
  /* The newest `startxref` names no section. */
  bytes.replace(bytes.rfind("startxref") + 10, 1, "9");
  SignedFile file(bytes);
  ASSERT_TRUE(gpdf_doc_is_repaired(file.doc));
  Verified v(file);
  EXPECT_EQ(v.r.problems, GPDF_SIGNATURE_REPAIRED);
  EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_NOT_CHECKABLE);
  EXPECT_EQ(file.revisions(), 0u);
}

TEST(Signature, AFormThisDoesNotVerifyIsSaidToBeSo) {
  SignedFile file(replaced(sample("pkcs7-rsa"), "/adbe.pkcs7.detached",
      "/adbe.pkcs7.unknown "));
  EXPECT_EQ(file.signature(0).format, GPDF_SIGNATURE_OTHER);
  Verified v(file);
  EXPECT_EQ(v.r.problems, GPDF_SIGNATURE_UNSUPPORTED);
  EXPECT_EQ(v.r.signature, GPDF_VERDICT_UNSUPPORTED);
}

/* A time-stamp is a token, and a signature of the file's bytes is none. */
TEST(Signature, AMessageThatIsNoTokenIsNoTimeStamp) {
  SignedFile file(replaced(sample("pkcs7-rsa"), "/adbe.pkcs7.detached",
      "/ETSI.RFC3161       "));
  EXPECT_EQ(file.signature(0).format, GPDF_SIGNATURE_TIMESTAMP);
  Verified v(file);
  EXPECT_EQ(v.r.problems, GPDF_SIGNATURE_MALFORMED);
  EXPECT_EQ(v.r.signature, GPDF_VERDICT_NOT_CHECKED);
  EXPECT_FALSE(v.r.stamped);
}

TEST(Signature, APdfSignatureHasOneSigner) {
  SignedFile file(sample("two-signers"));
  Verified v(file);
  EXPECT_EQ(v.r.problems, GPDF_SIGNATURE_SIGNERS);
  EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_NOT_CHECKABLE);
  EXPECT_EQ(v.r.signature, GPDF_VERDICT_NOT_CHECKED);
}

TEST(Signature, ADetachedFormMayNotCarryItsContent) {
  /* The longer name takes its room from the padding, so nothing moves. */
  SignedFile carried(replaced(replaced(sample("pkcs7-sha1"),
      "/adbe.pkcs7.sha1", "/ETSI.CAdES.detached"), "[0 399    ", "[0 399"));
  EXPECT_EQ(Verified(carried).r.problems, GPDF_SIGNATURE_MALFORMED);
  /* And the form that holds a digest must hold one. */
  SignedFile bare(replaced(sample("pkcs7-rsa"), "/adbe.pkcs7.detached",
      "/adbe.pkcs7.sha1    "));
  EXPECT_EQ(Verified(bare).r.problems, GPDF_SIGNATURE_MALFORMED);
}

namespace {

/* A file of the test hierarchy: root, an intermediate, a signer. */
string pki(const string & name) {
  std::ifstream in("tests/data/signatures/trust/" + name, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  EXPECT_FALSE(out.str().empty()) << name;
  return out.str();
}

/* Judge `file`'s signature against the named anchor, with `held` of the
 * hierarchy's lists and responses, an hour into the signer's validity plus
 * `later`. */
struct Judged {
  GPDF_TrustReport r = {};
  std::vector<string> bytes;

  Judged(const string & file, const std::vector<string> & held = {},
      const char * anchor = "root.der", int64_t later = 0,
      bool soft = false) {
    SignedFile loaded(file);
    const string leaf = pki("signer.der");
    GCERT_X509 signer;
    EXPECT_EQ(gcert_x509_parse(leaf.data(), leaf.size(), &signer), GCERT_OK);
    const int64_t time = signer.not_before + 3600 + later;
    GCERT_TrustStore * anchors = nullptr;
    EXPECT_EQ(gcert_trust_new(nullptr, nullptr, &anchors), GCERT_OK);
    const string root = pki(anchor);
    EXPECT_EQ(
        gcert_trust_add_der(anchors, root.data(), root.size()), GCERT_OK);
    for (const string & name : held) {
      bytes.push_back(pki(name));
    }
    std::vector<GPDF_Evidence> evidence;
    for (size_t i = 0; i < held.size(); i++) {
      const string & name = held[i];
      evidence.push_back(
          {name.find(".crl") != string::npos    ? GPDF_EVIDENCE_CRL
              : name.find("ocsp") != string::npos ? GPDF_EVIDENCE_OCSP
                                                  : GPDF_EVIDENCE_CERTIFICATE,
              bytes[i].data(), bytes[i].size()});
    }
    GCERT_RevocationPolicy policy;
    gcert_revocation_policy_default(&policy);
    policy.soft_fail = soft;
    GPDF_TrustOptions options = {
        anchors, time, evidence.data(), evidence.size(), &policy, false};
    EXPECT_EQ(
        gpdf_doc_signature_trust(loaded.doc, 0, &options, &r), GPDF_OK);
    gcert_trust_free(anchors);
  }
  ~Judged() {
    gpdf_trust_report_clear(&r);
  }
  size_t missing() const {
    return r.revocation ? r.revocation->target_count : 0;
  }
};

} // namespace

TEST(Trust, EveryCombinationOfEvidence) {
  const string signed_file = pki("signed.pdf");
  const struct {
    std::vector<string> held;
    GPDF_Trust trust;
    size_t missing;
  } cases[] = {
      {{}, GPDF_TRUST_UNKNOWN_REVOCATION, 2},
      /* The intermediate's status, or the signer's, is not enough. */
      {{"root.crl"}, GPDF_TRUST_UNKNOWN_REVOCATION, 1},
      {{"ca.crl"}, GPDF_TRUST_UNKNOWN_REVOCATION, 1},
      {{"signer.ocsp"}, GPDF_TRUST_UNKNOWN_REVOCATION, 1},
      {{"root.crl", "ca.crl"}, GPDF_TRUST_TRUSTED, 0},
      {{"root.crl", "signer.ocsp"}, GPDF_TRUST_TRUSTED, 0},
      /* A response for the intermediate, not only for the signer. */
      {{"ca.ocsp", "signer.ocsp"}, GPDF_TRUST_TRUSTED, 0},
      {{"root.crl", "ca.crl", "signer.ocsp"}, GPDF_TRUST_TRUSTED, 0},
      {{"root.crl", "ca-revoked.crl"}, GPDF_TRUST_REVOKED, 0},
      {{"root.crl", "signer-revoked.ocsp"}, GPDF_TRUST_REVOKED, 0},
      /* One good answer does not outweigh one that says revoked. */
      {{"root.crl", "ca.crl", "signer-revoked.ocsp"}, GPDF_TRUST_REVOKED, 0},
  };
  for (const auto & c : cases) {
    Judged j(signed_file, c.held);
    string held;
    for (const string & name : c.held) {
      held += name + " ";
    }
    EXPECT_EQ(j.r.trust, c.trust) << held;
    EXPECT_EQ(j.missing(), c.missing) << held;
    EXPECT_EQ(j.r.path_length, 3u) << held;
    EXPECT_EQ(j.r.from_file, 2u) << held;
  }
}

TEST(Trust, TheFilesOwnEvidenceIsUsed) {
  Judged j(pki("signed-dss.pdf"));
  EXPECT_EQ(j.r.trust, GPDF_TRUST_TRUSTED);
  EXPECT_EQ(j.missing(), 0u);
  EXPECT_FALSE(j.r.revocation_unchecked);
  /* Two certificates in the signature; a certificate, two lists and a
   * response in the /DSS. */
  EXPECT_EQ(j.r.from_file, 6u);
}

TEST(Trust, NoPathAndNoCertificate) {
  Judged stranger(pki("signed.pdf"), {}, "ca.der");
  /* Anchored at the intermediate, the path is shorter. */
  EXPECT_EQ(stranger.r.path_length, 2u);
  /* A signer's certificate is not an anchor for itself unless it signed
   * itself. */
  Judged leaf(pki("signed.pdf"), {}, "signer.der");
  EXPECT_EQ(leaf.r.trust, GPDF_TRUST_UNTRUSTED);
  /* Not even a certificate that signed itself. */
  SignedFile own(sample("pkcs7-rsa"));
  Verified verified(own);
  GCERT_TrustStore * anchors = nullptr;
  ASSERT_EQ(gcert_trust_new(nullptr, nullptr, &anchors), GCERT_OK);
  ASSERT_EQ(gcert_trust_add_der(anchors, verified.r.certificate,
                verified.r.certificate_len),
      GCERT_OK);
  GCERT_X509 certificate;
  ASSERT_EQ(gcert_x509_parse(verified.r.certificate,
                verified.r.certificate_len, &certificate),
      GCERT_OK);
  GPDF_TrustOptions options = {
      anchors, certificate.not_before + 3600, nullptr, 0, nullptr, false};
  GPDF_TrustReport itself = {};
  ASSERT_EQ(
      gpdf_doc_signature_trust(own.doc, 0, &options, &itself), GPDF_OK);
  EXPECT_EQ(itself.trust, GPDF_TRUST_UNTRUSTED);
  gpdf_trust_report_clear(&itself);
  gcert_trust_free(anchors);
  Judged other(sample("pkcs7-rsa"));
  EXPECT_EQ(other.r.trust, GPDF_TRUST_UNTRUSTED);
  EXPECT_EQ(other.r.chain, GCERT_CHAIN_UNKNOWN_ISSUER);
  EXPECT_EQ(other.r.revocation, nullptr);
  Judged early(pki("signed.pdf"), {"root.crl", "ca.crl"}, "root.der",
      -INT64_C(3650) * 86400);
  EXPECT_EQ(early.r.trust, GPDF_TRUST_EXPIRED);
}

TEST(Trust, SoftFailTrustsAndSaysSo) {
  Judged j(pki("signed.pdf"), {}, "root.der", 0, true);
  EXPECT_EQ(j.r.trust, GPDF_TRUST_TRUSTED);
  EXPECT_TRUE(j.r.revocation_unchecked);
  EXPECT_EQ(j.missing(), 2u);
}

namespace {

/* `file` with `names` of the hierarchy added as evidence and appended. */
string with_evidence(const string & file, const std::vector<string> & names,
    GPDF_Result expected = GPDF_OK) {
  SignedFile loaded(file);
  std::vector<string> bytes;
  std::vector<GPDF_Evidence> evidence;
  for (const string & name : names) {
    bytes.push_back(name == "junk" ? "0\x03\x02\x01\x01" : pki(name));
  }
  for (size_t i = 0; i < names.size(); i++) {
    const string & name = names[i];
    evidence.push_back(
        {name.find(".crl") != string::npos    ? GPDF_EVIDENCE_CRL
            : name.find("ocsp") != string::npos ? GPDF_EVIDENCE_OCSP
                                                : GPDF_EVIDENCE_CERTIFICATE,
            bytes[i].data(), bytes[i].size()});
  }
  EXPECT_EQ(gpdf_doc_add_evidence(loaded.doc, evidence.data(),
                evidence.size()),
      expected);
  GPDF_SaveOptions save = {};
  save.mode = GPDF_SAVE_APPEND;
  uint8_t * out = nullptr;
  size_t length = 0;
  EXPECT_EQ(gpdf_doc_save_to_memory(loaded.doc, &save, &out, &length),
      GPDF_OK);
  string made(reinterpret_cast<char *>(out), length);
  free(out);
  return made;
}

size_t times(const string & in, const string & what) {
  size_t n = 0;
  for (size_t at = in.find(what); at != string::npos;
       at = in.find(what, at + 1)) {
    n++;
  }
  return n;
}

} // namespace

TEST(Evidence, WhatIsAddedMakesTheFileJudgeItself) {
  const string before = pki("signed.pdf");
  const string after =
      with_evidence(before, {"root.crl", "ca.crl", "signer.ocsp", "ca.der"});
  EXPECT_EQ(after.substr(0, before.size()), before);
  Judged j(after);
  EXPECT_EQ(j.r.trust, GPDF_TRUST_TRUSTED);
  EXPECT_EQ(j.r.from_file, 6u);
  SignedFile loaded(after);
  Verified v(loaded);
  EXPECT_EQ(v.r.signature, GPDF_VERDICT_VERIFIES);
  EXPECT_EQ(v.r.integrity, GPDF_INTEGRITY_INTACT);
  GPDF_ChangeReport changes = {};
  ASSERT_EQ(gpdf_doc_signature_changes(loaded.doc, 0, nullptr, 0, &changes), GPDF_OK);
  EXPECT_EQ(changes.verdict, GPDF_CHANGES_PERMITTED);
  gpdf_change_report_clear(loaded.doc, &changes);
}

TEST(Evidence, WhatIsThereIsKeptAndNotAddedTwice) {
  const string before = pki("signed-dss.pdf");
  const string same = with_evidence(before, {"root.crl", "ca.crl"});
  EXPECT_EQ(same, before);
  const string more = with_evidence(before, {"ca.crl", "ca.ocsp", "ca.ocsp"});
  Judged j(more);
  EXPECT_EQ(j.r.from_file, 7u);
  EXPECT_EQ(with_evidence(more, {"ca.ocsp"}), more);
  /* One stream of evidence, beside any cross-reference stream. */
  const string appended = more.substr(before.size());
  EXPECT_EQ(times(appended, "endstream"), 1 + times(appended, "/XRef"));
}

TEST(Evidence, AnItemThatIsNotItsKindChangesNothing) {
  const string before = pki("signed.pdf");
  EXPECT_EQ(with_evidence(before, {"root.crl", "junk"}, GPDF_ERR_INVALID),
      before);
  SignedFile loaded(before);
  const string crl = pki("root.crl");
  const GPDF_Evidence wrong = {
      GPDF_EVIDENCE_CERTIFICATE, crl.data(), crl.size()};
  EXPECT_EQ(
      gpdf_doc_add_evidence(loaded.doc, &wrong, 1), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_add_evidence(loaded.doc, nullptr, 1), GPDF_ERR_INVALID);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

string stamped(const string & name) {
  std::ifstream in(
      "tests/data/signatures/stamped/" + name, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  EXPECT_FALSE(out.str().empty()) << name;
  return out.str();
}

/* Judge the time-stamped file's signature `years` after its certificate was
 * made, against the named anchors, with `held` of the lists. */
struct Later {
  GPDF_TrustReport r = {};
  int64_t made = 0;
  int64_t now = 0;

  Later(const std::vector<string> & held, bool at_stamp = true,
      const std::vector<string> & anchor_names = {"root.der", "tsa-root.der"},
      int years = 10) {
    SignedFile loaded(stamped("signed.pdf"));
    const string leaf = stamped("signer.der");
    GCERT_X509 signer;
    EXPECT_EQ(gcert_x509_parse(leaf.data(), leaf.size(), &signer), GCERT_OK);
    made = signer.not_before;
    now = made + int64_t(years) * 365 * 86400 + 3600;
    GCERT_TrustStore * anchors = nullptr;
    EXPECT_EQ(gcert_trust_new(nullptr, nullptr, &anchors), GCERT_OK);
    for (const string & name : anchor_names) {
      const string root = stamped(name);
      EXPECT_EQ(
          gcert_trust_add_der(anchors, root.data(), root.size()), GCERT_OK);
    }
    std::vector<string> bytes;
    for (const string & name : held) {
      bytes.push_back(stamped(name));
    }
    std::vector<GPDF_Evidence> evidence;
    for (const string & one : bytes) {
      evidence.push_back({GPDF_EVIDENCE_CRL, one.data(), one.size()});
    }
    GPDF_TrustOptions options = {anchors, now, evidence.data(),
        evidence.size(), nullptr, at_stamp};
    EXPECT_EQ(
        gpdf_doc_signature_trust(loaded.doc, 0, &options, &r), GPDF_OK);
    gcert_trust_free(anchors);
  }
  ~Later() {
    gpdf_trust_report_clear(&r);
  }
};

const std::vector<string> LISTS = {
    "root.crl", "tsa-root.crl", "tsa-ca.crl", "ca.crl"};

} // namespace

TEST(Trust, ALapsedCertificateIsGoodAtItsTimeStamp) {
  Later plain(LISTS, false);
  EXPECT_EQ(plain.r.trust, GPDF_TRUST_EXPIRED);
  EXPECT_EQ(plain.r.stamp_trust, GPDF_TRUST_NOT_CHECKED);
  EXPECT_EQ(plain.r.judged_at, plain.now);
  Later then(LISTS);
  EXPECT_EQ(then.r.stamp_trust, GPDF_TRUST_TRUSTED);
  EXPECT_EQ(then.r.trust, GPDF_TRUST_TRUSTED);
  EXPECT_TRUE(then.r.at_stamp);
  EXPECT_GT(then.r.judged_at, then.made + 29 * 86400);
  EXPECT_LT(then.r.judged_at, then.made + 31 * 86400);
}

TEST(Trust, ARevocationCountsByWhenItWas) {
  Later after({"root.crl", "tsa-root.crl", "tsa-ca.crl", "ca-revoked-after.crl"});
  EXPECT_EQ(after.r.trust, GPDF_TRUST_TRUSTED);
  Later before({"root.crl", "tsa-root.crl", "tsa-ca.crl", "ca-revoked-before.crl"});
  EXPECT_EQ(before.r.trust, GPDF_TRUST_REVOKED);
  EXPECT_TRUE(before.r.at_stamp);
  /* And the signer's status is still asked for. */
  Later without({"root.crl", "tsa-root.crl", "tsa-ca.crl"});
  EXPECT_EQ(without.r.trust, GPDF_TRUST_UNKNOWN_REVOCATION);
  ASSERT_NE(without.r.revocation, nullptr);
  EXPECT_EQ(without.r.revocation->target_count, 1u);
}

TEST(Trust, ATimeStampFromAnUntrustedAuthoritySaysNothing) {
  Later stranger(LISTS, true, {"root.der"});
  EXPECT_EQ(stranger.r.stamp_trust, GPDF_TRUST_UNTRUSTED);
  EXPECT_FALSE(stranger.r.at_stamp);
  EXPECT_EQ(stranger.r.trust, GPDF_TRUST_EXPIRED);
  /* Nor does one whose revocation cannot be told. */
  Later unknown({"root.crl", "ca.crl"});
  EXPECT_EQ(unknown.r.stamp_trust, GPDF_TRUST_UNKNOWN_REVOCATION);
  EXPECT_FALSE(unknown.r.at_stamp);
  EXPECT_EQ(unknown.r.trust, GPDF_TRUST_EXPIRED);
  /* A clock before the time-stamp does not reach forward to it. */
  Later early(LISTS, true, {"root.der", "tsa-root.der"}, 0);
  EXPECT_EQ(early.r.trust, GPDF_TRUST_TRUSTED);
  EXPECT_EQ(early.r.stamp_trust, GPDF_TRUST_NOT_CHECKED);
  EXPECT_EQ(early.r.judged_at, early.now);
}

