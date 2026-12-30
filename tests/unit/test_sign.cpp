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
 * Signing: what is written verifies, leaves what was there alone, and is
 * refused where it should be.
 */

#include "../files.hpp"

#include <ghoti.io/pdf/changes.h>
#include <ghoti.io/pdf/form.h>
#include <ghoti.io/pdf/sign.h>

#include <ghoti.io/certificate/key.h>
#include <ghoti.io/certificate/tsp.h>

#include <cstring>
#include <fstream>
#include <sstream>

using namespace files;

namespace {

string slurp(const string & name) {
  std::ifstream in("tests/data/sign/" + name, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  EXPECT_FALSE(out.str().empty()) << name;
  return out.str();
}

struct Signer {
  string certificate;
  GCERT_Key * key = nullptr;
  GPDF_SignOptions options = {};

  explicit Signer(const string & kind = "ec")
      : certificate(slurp(kind + ".cert.der")) {
    const string pem = slurp(kind + ".key.pem");
    EXPECT_EQ(gcert_key_from_pem(
                  nullptr, pem.data(), pem.size(), nullptr, 0, nullptr, &key),
        GCERT_OK);
    options.certificate = certificate.data();
    options.certificate_len = certificate.size();
    options.key = key;
  }
  ~Signer() { gcert_key_free(key); }
};

const std::vector<string> PAGE = {"<</Type /Catalog /Pages 2 0 R>>",
    "<</Type /Pages /Kids [3 0 R] /Count 1>>",
    "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100]>>"};

string sign(const string & bytes, const GPDF_SignOptions & options,
    GPDF_Result expected = GPDF_OK) {
  Loaded l(bytes);
  uint8_t * out = nullptr;
  size_t length = 0;
  EXPECT_EQ(gpdf_doc_sign(l.doc, &options, &out, &length), expected);
  string made(out ? reinterpret_cast<char *>(out) : "", length);
  free(out);
  return made;
}

/* What verifying says of the signature `index` of a file. */
struct Checked {
  size_t count = 0;
  GPDF_Signature signature = {};
  GPDF_SignatureReport report = {};
  Loaded l;

  explicit Checked(const string & bytes, size_t index = 0) : l(bytes) {
    EXPECT_EQ(gpdf_doc_signature_count(l.doc, &count), GPDF_OK);
    if (index < count) {
      EXPECT_EQ(gpdf_doc_signature(l.doc, index, &signature), GPDF_OK);
      EXPECT_EQ(
          gpdf_doc_signature_verify(l.doc, index, &report), GPDF_OK);
    }
  }
  ~Checked() { gpdf_signature_report_clear(l.doc, &report); }

  bool good() const {
    return report.integrity == GPDF_INTEGRITY_INTACT &&
        report.signature == GPDF_VERDICT_VERIFIES && !report.problems &&
        !report.cms_problems;
  }
};

TEST(Sign, AnUpdateHoldsASignatureOverTheWholeFile) {
  for (const char * kind : {"ec", "rsa"}) {
    Signer signer(kind);
    const string before = file(PAGE);
    const string after = sign(before, signer.options);
    ASSERT_GT(after.size(), before.size()) << kind;
    EXPECT_EQ(after.substr(0, before.size()), before);
    Checked c(after);
    ASSERT_EQ(c.count, 1u);
    EXPECT_TRUE(c.good()) << kind << c.report.problems;
    EXPECT_TRUE(c.report.whole_file);
    EXPECT_EQ(c.signature.format, GPDF_SIGNATURE_CADES);
    EXPECT_STREQ(c.signature.name, "Signature1");
    EXPECT_EQ(c.signature.permits, 0);
    EXPECT_FALSE(c.report.has_claimed_time);
    EXPECT_EQ(string(reinterpret_cast<char *>(c.report.certificate),
                  c.report.certificate_len),
        signer.certificate);
    EXPECT_TRUE(holds(after, "/SigFlags 3"));
    EXPECT_TRUE(holds(after, "/F 132"));
    EXPECT_FALSE(holds(after, "/AP"));
    /* The field is its own widget, which Poppler needs, and on the page. */
    EXPECT_FALSE(holds(after, "/Kids [4"));
    EXPECT_TRUE(holds(after, "/Annots [4 0 R]"));
    EXPECT_TRUE(holds(after, "/Subtype /Widget /Rect [0.0 0.0 0.0 0.0]"));
  }
}

TEST(Sign, TheChainIsCarried) {
  Signer signer;
  const string other = slurp("rsa.cert.der");
  const GCERT_CmsValue chain[] = {
      {reinterpret_cast<const unsigned char *>(other.data()), other.size()}};
  signer.options.chain = chain;
  signer.options.chain_count = 1;
  /* Its octets, as the hexadecimal of `/Contents` writes them. */
  string hex;
  for (unsigned char c : other) {
    hex += "0123456789ABCDEF"[c >> 4];
    hex += "0123456789ABCDEF"[c & 15];
  }
  const string after = sign(file(PAGE), signer.options);
  EXPECT_TRUE(holds(after, hex));
  Checked c(after);
  EXPECT_TRUE(c.good());
}

TEST(Sign, ASecondSignatureLeavesTheFirstStanding) {
  Signer first;
  Signer second("rsa");
  const string once = sign(file(PAGE), first.options);
  const string twice = sign(once, second.options);
  EXPECT_EQ(twice.substr(0, once.size()), once);
  Checked a(twice, 0);
  Checked b(twice, 1);
  ASSERT_EQ(a.count, 2u);
  EXPECT_TRUE(a.good());
  EXPECT_FALSE(a.report.whole_file);
  EXPECT_TRUE(b.good());
  EXPECT_TRUE(b.report.whole_file);
  EXPECT_STREQ(b.signature.name, "Signature2");
}

TEST(Sign, AVisibleSignatureShowsItsLines) {
  Signer signer;
  const char * lines[] = {"Signed by (Ann\\) Caf\xC3\xA9", "Today"};
  signer.options.rect = {10, 10, 110, 40};
  signer.options.lines = lines;
  signer.options.line_count = 2;
  signer.options.format = GPDF_SIGNATURE_PKCS7_DETACHED;
  signer.options.has_time = true;
  signer.options.time = 1700000000;
  signer.options.reason = "Because";
  signer.options.field = "Approval";
  const string after = sign(file(PAGE), signer.options);
  Checked c(after);
  ASSERT_EQ(c.count, 1u);
  EXPECT_TRUE(c.good());
  EXPECT_EQ(c.signature.format, GPDF_SIGNATURE_PKCS7_DETACHED);
  EXPECT_STREQ(c.signature.name, "Approval");
  EXPECT_TRUE(c.report.has_claimed_time);
  EXPECT_EQ(c.report.claimed_time, 1700000000);
  EXPECT_TRUE(holds(after, "(D:20231114221320Z)"));
  EXPECT_TRUE(holds(after, "/Reason (Because)"));
  EXPECT_TRUE(holds(after,
      "BT /F 10.714 Tf 12.856 TL 2 27.857 Td\n"
      "(Signed by \\050Ann\\134\\051 Caf\xE9)'\n(Today)'\nET"));
  signer.options.lines = nullptr;
  signer.options.line_count = 0;
  EXPECT_FALSE(holds(sign(file(PAGE), signer.options), "/AP"));
}

TEST(Sign, AnEmptyFieldIsSignedWhereItIs) {
  Signer signer;
  signer.options.field = "Here";
  const string form = file({"<</Type /Catalog /Pages 2 0 R /AcroForm "
                            "<</Fields [4 0 R]>>>>",
      PAGE[1],
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 100] /Annots [4 0 R]>>",
      "<</FT /Sig /T (Here) /Type /Annot /Subtype /Widget "
      "/Rect [0 0 100 20]>>"});
  const char * lines[] = {"x"};
  signer.options.lines = lines;
  signer.options.line_count = 1;
  const string after = sign(form, signer.options);
  Checked c(after);
  ASSERT_EQ(c.count, 1u);
  EXPECT_TRUE(c.good());
  EXPECT_STREQ(c.signature.name, "Here");
  EXPECT_TRUE(holds(after, "/AP <</N "));
  /* Its flags are its maker's. */
  EXPECT_FALSE(holds(after, "/F 132"));
  /* It has a value now, and is not signed again. */
  sign(after, signer.options, GPDF_ERR_INVALID);
}

TEST(Sign, ACertificationSaysWhatMayFollow) {
  Signer signer;
  signer.options.certify = 2;
  const string certified = sign(file(PAGE), signer.options);
  Checked c(certified);
  EXPECT_TRUE(c.good());
  EXPECT_EQ(c.signature.permits, 2);
  EXPECT_TRUE(holds(certified, "/DocMDP "));
  /* Only the first signature certifies. */
  sign(certified, signer.options, GPDF_ERR_INVALID);
  signer.options.certify = 0;
  /* A field cannot be added now, so another's is added before certifying. */
  sign(certified, signer.options, GPDF_ERR_UNSUPPORTED);
  signer.options.certify = 2;
  Loaded l(file(PAGE));
  const GPDF_NewWidget widget = {0, {0, 0, 0, 0}, nullptr};
  GPDF_NewField field = {};
  field.name = "Theirs";
  field.type = GPDF_FIELD_SIGNATURE;
  field.widgets = &widget;
  field.widget_count = 1;
  size_t index = 0;
  ASSERT_EQ(gpdf_doc_field_add(l.doc, &field, &index), GPDF_OK);
  uint8_t * out = nullptr;
  size_t length = 0;
  ASSERT_EQ(
      gpdf_doc_sign(l.doc, &signer.options, &out, &length), GPDF_OK);
  const string both(reinterpret_cast<char *>(out), length);
  free(out);
  signer.options.certify = 0;
  signer.options.field = "Theirs";
  Checked second(sign(both, signer.options), 1);
  ASSERT_EQ(second.count, 2u);
  EXPECT_TRUE(second.good());
  /* Fields come in their order: theirs, then the certification. */
  GPDF_ChangeReport changes = {};
  ASSERT_EQ(
      gpdf_doc_signature_changes(second.l.doc, 1, nullptr, 0, &changes),
      GPDF_OK);
  EXPECT_EQ(changes.verdict, GPDF_CHANGES_PERMITTED);
  gpdf_change_report_clear(second.l.doc, &changes);
  signer.options.field = nullptr;
  /* Level 1 forbids even a field that was there. */
  const string fields = file({"<</Type /Catalog /Pages 2 0 R /AcroForm "
                              "<</Fields [4 0 R]>>>>",
      PAGE[1], PAGE[2], "<</FT /Sig /T (Theirs)>>"});
  signer.options.certify = 1;
  const string closed = sign(fields, signer.options);
  signer.options.certify = 0;
  signer.options.field = "Theirs";
  sign(closed, signer.options, GPDF_ERR_UNSUPPORTED);
}

TEST(Sign, TwoStepsForASignatureMadeElsewhere) {
  Signer signer;
  GPDF_SignOptions options = signer.options;
  options.key = nullptr;
  Loaded l(file(PAGE));
  GPDF_PreparedSignature prepared;
  ASSERT_EQ(gpdf_doc_sign_prepare(l.doc, &options, &prepared), GPDF_OK);
  EXPECT_EQ(prepared.digest_length, 32u);
  EXPECT_GT(prepared.attributes_length, 0u);
  unsigned char signature[256];
  size_t length = 0;
  ASSERT_EQ(gcert_key_sign_digest(signer.key, GCERT_SIG_ECDSA_P256_SHA256,
                prepared.digest, prepared.digest_length, signature,
                sizeof signature, &length),
      GCERT_OK);
  string bytes(reinterpret_cast<char *>(prepared.file), prepared.length);
  const size_t contents = prepared.contents;
  const size_t room = prepared.contents_length;
  gpdf_prepared_signature_clear(l.doc, &prepared);

  auto * data = reinterpret_cast<uint8_t *>(&bytes[0]);
  /* One over another file is not put in. */
  string other = bytes;
  other[5] = '6';
  const string kept = other;
  EXPECT_EQ(gpdf_sign_complete(nullptr, &options,
                reinterpret_cast<uint8_t *>(&other[0]), other.size(),
                contents, room, signature, length),
      GPDF_ERR_MISMATCH);
  EXPECT_EQ(other, kept);
  EXPECT_EQ(gpdf_sign_complete(nullptr, &options, data, bytes.size(),
                contents + 1, room, signature, length),
      GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_sign_complete(nullptr, &options, data, bytes.size(),
                contents, room, signature, length),
      GPDF_OK);
  Checked c(bytes);
  EXPECT_TRUE(c.good());
  EXPECT_TRUE(c.report.whole_file);
}

TEST(Sign, AnEncryptedDocumentKeepsItsSignatureReadable) {
  Signer signer;
  GPDF_EncryptOptions encrypt = {};
  encrypt.owner_password = "o";
  encrypt.owner_password_length = 1;
  Loaded plain(file(PAGE));
  GPDF_SaveOptions save = {};
  save.mode = GPDF_SAVE_REWRITE;
  save.encryption = GPDF_ENCRYPTION_SET;
  save.encrypt = &encrypt;
  uint8_t * data = nullptr;
  size_t length = 0;
  ASSERT_EQ(
      gpdf_doc_save_to_memory(plain.doc, &save, &data, &length), GPDF_OK);
  const string locked(reinterpret_cast<char *>(data), length);
  free(data);
  signer.options.reason = "Secret";
  const string after = sign(locked, signer.options);
  EXPECT_FALSE(holds(after, "Secret"));
  Checked c(after);
  EXPECT_TRUE(c.good()) << c.report.problems;
}

TEST(Sign, WhatDoesNotGoTogetherIsRefused) {
  Signer signer;
  const string before = file(PAGE);
  GPDF_SignOptions options = signer.options;
  options.key = nullptr;
  sign(before, options, GPDF_ERR_INVALID);
  options = signer.options;
  options.certificate_len = 0;
  sign(before, options, GPDF_ERR_INVALID);
  options = signer.options;
  options.certify = 4;
  sign(before, options, GPDF_ERR_INVALID);
  options = signer.options;
  options.format = GPDF_SIGNATURE_PKCS7_SHA1;
  sign(before, options, GPDF_ERR_INVALID);
  options = signer.options;
  options.reserve = 100;
  sign(before, options, GPDF_ERR_LIMIT);
  Signer other("rsa");
  options = signer.options;
  options.key = other.key;
  sign(before, options, GPDF_ERR_MISMATCH);
  const char * lines[] = {"\xE2\x82\xAC"};
  options = signer.options;
  options.rect = {0, 0, 50, 20};
  options.lines = lines;
  options.line_count = 1;
  sign(before, options, GPDF_ERR_UNSUPPORTED);
  /* A file that had to be repaired cannot be appended to. */
  string damaged = before;
  damaged.resize(damaged.find("xref"));
  sign(damaged, signer.options, GPDF_ERR_UNSUPPORTED);
}

/* ---- Time-stamps --------------------------------------------------------- */

string der(uint8_t tag, const string & body) {
  string out(1, static_cast<char>(tag));
  if (body.size() < 128) {
    out += static_cast<char>(body.size());
  }
  else {
    out += '\x82';
    out += static_cast<char>(body.size() >> 8);
    out += static_cast<char>(body.size());
  }
  return out + body;
}

string bytes_of(const unsigned char * at, size_t n) {
  return string(reinterpret_cast<const char *>(at), n);
}

/* A time-stamping authority of the tests' own. */
struct Authority {
  enum Fault { NONE, REFUSES, OTHER_NONCE, OTHER_IMPRINT, FAILS, NOT_DER };
  Fault fault = NONE;
  Signer signer{"tsa"};
  int asked = 0;

  static GPDF_Result answer(void * context, const uint8_t * request,
      size_t request_length, uint8_t * response, size_t capacity,
      size_t * response_length) {
    Authority & a = *static_cast<Authority *>(context);
    a.asked++;
    if (a.fault == FAILS) {
      return GPDF_ERR_IO;
    }
    GCERT_TspRequest asked;
    EXPECT_EQ(
        gcert_tsp_request_parse(request, request_length, &asked), GCERT_OK);
    EXPECT_EQ(asked.cert_req, 1);
    EXPECT_EQ(asked.digest_len, 32u);
    string digest = bytes_of(asked.digest, asked.digest_len);
    string nonce = bytes_of(asked.nonce, asked.nonce_len);
    EXPECT_GT(nonce.size(), 8u);
    if (a.fault == OTHER_NONCE) {
      nonce[nonce.size() - 1] ^= 1;
    }
    if (a.fault == OTHER_IMPRINT) {
      digest[0] ^= 1;
    }
    if (!nonce.empty() && (nonce[0] & 0x80)) {
      nonce.insert(0, 1, '\0');
    }
    const string sha256("\x60\x86\x48\x01\x65\x03\x04\x02\x01", 9);
    const string info = der(0x30,
        der(0x02, "\x01") + der(0x06, "\x2A\x03") +
            der(0x30,
                der(0x30, der(0x06, sha256) + string("\x05\x00", 2)) +
                    der(0x04, digest)) +
            der(0x02, "\x07") + der(0x18, "20271227000000Z") +
            der(0x02, nonce));
    static const char TSTINFO[] =
        "\x2A\x86\x48\x86\xF7\x0D\x01\x09\x10\x01\x04";
    GCERT_CmsNewMessage message = {};
    GCERT_CmsNewSigner signer = {};
    message.content.type = TSTINFO;
    message.content.type_len = sizeof TSTINFO - 1;
    message.content.data = info.data();
    message.content.data_len = info.size();
    signer.certificate = a.signer.certificate.data();
    signer.certificate_len = a.signer.certificate.size();
    signer.key = a.signer.key;
    message.signers = &signer;
    message.signer_count = 1;
    unsigned char * token = nullptr;
    size_t token_length = 0;
    EXPECT_EQ(
        gcert_cms_sign(nullptr, &message, &token, &token_length), GCERT_OK);
    string said = a.fault == REFUSES
        ? der(0x30, der(0x30, der(0x02, "\x02")))
        : der(0x30,
              der(0x30, der(0x02, string(1, '\0'))) +
                  bytes_of(token, token_length));
    gcert_cms_encoding_free(nullptr, token);
    if (a.fault == NOT_DER) {
      said = "no";
    }
    EXPECT_LE(said.size(), capacity);
    memcpy(response, said.data(), said.size());
    *response_length = said.size();
    return GPDF_OK;
  }

  void into(GPDF_SignOptions & options) {
    options.timestamp = answer;
    options.timestamp_context = this;
  }
};

const int64_t STAMPED_AT = 1829865600; // 2027-12-27T00:00:00Z

void expect_stamped(const Checked & c, const Authority & a) {
  EXPECT_TRUE(c.report.stamped);
  EXPECT_EQ(c.report.stamp_time, STAMPED_AT);
  EXPECT_EQ(c.report.stamp_problems, 0u);
  EXPECT_EQ(c.report.stamp_weaknesses, 0u);
  const unsigned char * at = c.signature.format == GPDF_SIGNATURE_TIMESTAMP
      ? c.report.certificate
      : c.report.stamp_certificate;
  const size_t n = c.signature.format == GPDF_SIGNATURE_TIMESTAMP
      ? c.report.certificate_len
      : c.report.stamp_certificate_len;
  EXPECT_EQ(bytes_of(at, n), a.signer.certificate);
}

TEST(Sign, AnAuthorityStampsTheSignature) {
  Signer signer;
  Authority authority;
  authority.into(signer.options);
  const string after = sign(file(PAGE), signer.options);
  EXPECT_EQ(authority.asked, 1);
  Checked c(after);
  EXPECT_TRUE(c.good()) << c.report.problems << " " << c.report.cms_problems;
  expect_stamped(c, authority);
}

TEST(Sign, AStampChangedAfterwardsDoesNotVerifyAndTheSignatureStillDoes) {
  Signer signer;
  Authority authority;
  authority.into(signer.options);
  string after = sign(file(PAGE), signer.options);
  /* genTime, in the hexadecimal of /Contents, which no range covers. */
  const size_t at = after.find("3230323731323237");
  ASSERT_NE(at, string::npos);
  after[at + 15] = '8';
  Checked c(after);
  EXPECT_TRUE(c.good());
  EXPECT_TRUE(c.report.stamped);
  EXPECT_NE(c.report.stamp_problems, 0u);
}

TEST(Sign, TheSecondStepAsksForTheStamp) {
  Signer signer;
  Authority authority;
  GPDF_SignOptions options = signer.options;
  options.key = nullptr;
  authority.into(options);
  Loaded l(file(PAGE));
  GPDF_PreparedSignature prepared;
  ASSERT_EQ(gpdf_doc_sign_prepare(l.doc, &options, &prepared), GPDF_OK);
  EXPECT_EQ(authority.asked, 0);
  uint8_t signature[160];
  size_t length = 0;
  ASSERT_EQ(gcert_key_sign_digest(signer.key, GCERT_SIG_ECDSA_P256_SHA256,
                prepared.digest, prepared.digest_length, signature,
                sizeof signature, &length),
      GCERT_OK);
  ASSERT_EQ(gpdf_sign_complete(nullptr, &options, prepared.file,
                prepared.length, prepared.contents, prepared.contents_length,
                signature, length),
      GPDF_OK);
  Checked c(bytes_of(prepared.file, prepared.length));
  EXPECT_TRUE(c.good());
  expect_stamped(c, authority);
  gpdf_prepared_signature_clear(l.doc, &prepared);
}

TEST(Sign, ADocumentTimeStampCoversTheFileAndTheSignaturesBefore) {
  Signer signer;
  const string once = sign(file(PAGE), signer.options);
  Authority authority;
  GPDF_SignOptions options = {};
  options.format = GPDF_SIGNATURE_TIMESTAMP;
  authority.into(options);
  const string twice = sign(once, options);
  EXPECT_EQ(twice.substr(0, once.size()), once);
  EXPECT_TRUE(holds(twice, "/Type /DocTimeStamp"));
  {
    Checked c(twice, 0);
    ASSERT_EQ(c.count, 2u);
    EXPECT_TRUE(c.good());
    EXPECT_FALSE(c.report.stamped);
  }
  {
    Checked c(twice, 1);
    EXPECT_EQ(c.signature.format, GPDF_SIGNATURE_TIMESTAMP);
    EXPECT_TRUE(c.good()) << c.report.problems;
    EXPECT_TRUE(c.report.whole_file);
    EXPECT_EQ(c.report.weaknesses, 0u);
    expect_stamped(c, authority);
  }
  string altered = twice;
  altered[altered.find("200 100")] = '3';
  Checked c(altered, 1);
  EXPECT_EQ(c.report.integrity, GPDF_INTEGRITY_ALTERED);
  EXPECT_EQ(c.report.signature, GPDF_VERDICT_VERIFIES);
  EXPECT_NE(c.report.stamp_problems, 0u);
}

TEST(Sign, ADocumentTimeStampFollowsAnyCertification) {
  Signer signer;
  signer.options.certify = 1;
  const string certified = sign(file(PAGE), signer.options);
  Authority authority;
  GPDF_SignOptions options = {};
  options.format = GPDF_SIGNATURE_TIMESTAMP;
  authority.into(options);
  const string stamped = sign(certified, options);
  Checked c(stamped, 1);
  ASSERT_EQ(c.count, 2u);
  EXPECT_TRUE(c.good());
  GPDF_ChangeReport changes = {};
  ASSERT_EQ(gpdf_doc_signature_changes(c.l.doc, 0, nullptr, 0, &changes), GPDF_OK);
  EXPECT_EQ(changes.verdict, GPDF_CHANGES_PERMITTED);
  gpdf_change_report_clear(c.l.doc, &changes);
}

/* Old files hold these: SHA-1 is read for what it was, and said to be weak. */
TEST(Sign, ADocumentTimeStampSignedWithSha1IsReadAndCalledWeak) {
  Authority authority;
  GPDF_SignOptions options = {};
  options.format = GPDF_SIGNATURE_TIMESTAMP;
  authority.into(options);
  string after = sign(file(PAGE), options);
  const string reply = slurp("sha1signed.tsr");
  GCERT_TspResponse said;
  ASSERT_EQ(gcert_tsp_response_parse(reply.data(), reply.size(), &said),
      GCERT_OK);
  const size_t open = after.find('<', after.find("/Contents"));
  const size_t close = after.find('>', open);
  ASSERT_LT(2 * said.token_len, close - open - 1);
  for (size_t i = open + 1; i < close; i++) {
    after[i] = '0';
  }
  for (size_t i = 0; i < said.token_len; i++) {
    static const char DIGITS[] = "0123456789ABCDEF";
    after[open + 1 + 2 * i] = DIGITS[said.token[i] >> 4];
    after[open + 2 + 2 * i] = DIGITS[said.token[i] & 15];
  }
  Checked c(after);
  EXPECT_EQ(c.report.signature, GPDF_VERDICT_VERIFIES);
  /* The stamp is of other data, and that is all that is wrong with it. */
  EXPECT_EQ(c.report.stamp_problems, GCERT_TSP_PROBLEM_IMPRINT);
  EXPECT_NE(c.report.weaknesses & GCERT_CMS_WEAK_DIGEST, 0u);
}

TEST(Sign, AnAnswerThatIsNotWhatWasAskedIsRefused) {
  const struct {
    Authority::Fault fault;
    GPDF_Result result;
  } cases[] = {
      {Authority::REFUSES, GPDF_ERR_MISMATCH},
      {Authority::OTHER_NONCE, GPDF_ERR_MISMATCH},
      {Authority::OTHER_IMPRINT, GPDF_ERR_MISMATCH},
      {Authority::FAILS, GPDF_ERR_IO},
      {Authority::NOT_DER, GPDF_ERR_INVALID},
  };
  for (const auto & each : cases) {
    SCOPED_TRACE(each.fault);
    Signer signer;
    Authority authority;
    authority.fault = each.fault;
    authority.into(signer.options);
    EXPECT_EQ(sign(file(PAGE), signer.options, each.result), "");
    GPDF_SignOptions options = {};
    options.format = GPDF_SIGNATURE_TIMESTAMP;
    authority.into(options);
    EXPECT_EQ(sign(file(PAGE), options, each.result), "");
  }
}

TEST(Sign, ADocumentTimeStampTakesNoSignersThings) {
  Signer signer;
  Authority authority;
  GPDF_SignOptions options = signer.options;
  options.format = GPDF_SIGNATURE_TIMESTAMP;
  authority.into(options);
  EXPECT_EQ(sign(file(PAGE), options, GPDF_ERR_INVALID), "");
  options = {};
  options.format = GPDF_SIGNATURE_TIMESTAMP;
  EXPECT_EQ(sign(file(PAGE), options, GPDF_ERR_INVALID), "");
  authority.into(options);
  options.reason = "because";
  EXPECT_EQ(sign(file(PAGE), options, GPDF_ERR_INVALID), "");
  options.reason = nullptr;
  Loaded l(file(PAGE));
  GPDF_PreparedSignature prepared;
  EXPECT_EQ(
      gpdf_doc_sign_prepare(l.doc, &options, &prepared), GPDF_ERR_INVALID);
  uint8_t room[4] = {'<', '0', '0', '>'};
  EXPECT_EQ(gpdf_sign_complete(nullptr, &options, room, sizeof room, 0,
                sizeof room, "x", 1),
      GPDF_ERR_INVALID);
  EXPECT_EQ(authority.asked, 0);
  /* Refused before anything was added to the document. */
  Signer other;
  uint8_t * out = nullptr;
  size_t length = 0;
  ASSERT_EQ(gpdf_doc_sign(l.doc, &other.options, &out, &length), GPDF_OK);
  EXPECT_FALSE(holds(string(reinterpret_cast<char *>(out), length),
      "Signature2"));
  free(out);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
