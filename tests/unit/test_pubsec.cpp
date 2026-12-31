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
 * The public-key security handler: files pyHanko and PDFBox encrypted
 * (tests/data/pubsec) open with their recipients' keys, nothing else opens
 * them, and what is written encrypted reads back.  The certificates and keys
 * there are made for these tests.
 */

#include "../failing.hpp"
#include "../files.hpp"

#include <ghoti.io/certificate/key.h>

#include <cstring>
#include <fstream>
#include <sstream>

using namespace files;

namespace {

string contents(const string & path) {
  std::ifstream in("tests/data/" + path, std::ios::binary);
  EXPECT_TRUE(in.good()) << path;
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

/** A recipient: a certificate and the key of one, or of another. */
struct Who {
  string certificate;
  GCERT_Key * key = nullptr;

  explicit Who(const char * name, const char * key_of = nullptr)
      : certificate(contents(string("pubsec/") + name + ".cert.der")) {
    const string pem = contents(
        string("pubsec/") + (key_of ? key_of : name) + ".key.pem");
    EXPECT_EQ(gcert_key_from_pem(
                  nullptr, pem.data(), pem.size(), nullptr, 0, nullptr, &key),
        GCERT_OK);
  }
  Who(const Who &) = delete;
  ~Who() {
    gcert_key_free(key);
  }
  GPDF_Credential credential() const {
    GPDF_Credential c = {};
    c.certificate = certificate.data();
    c.certificate_length = certificate.size();
    c.key = key;
    return c;
  }
  GPDF_Recipient recipient(uint32_t permissions, bool owner = false) const {
    return {certificate.data(), certificate.size(), permissions, owner};
  }
};

struct Opened {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  GPDF_Result result = GPDF_ERR_INTERNAL;
  string bytes;

  explicit Opened(const string & content, const Who * who = nullptr,
      const GPDF_Allocator * allocator = nullptr)
      : bytes(content) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    GPDF_LoadOptions options = {};
    GPDF_Credential credential = {};
    if (who) {
      credential = who->credential();
      options.credential = &credential;
    }
    result = gpdf_doc_load(allocator, source, &options, &doc);
  }
  Opened(const Opened &) = delete;
  ~Opened() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }
  GPDF_Result authenticate(const Who & who) {
    const GPDF_Credential c = who.credential();
    return gpdf_doc_authenticate_credential(doc, &c);
  }
  GPDF_Encryption how() const {
    GPDF_Encryption e = {};
    EXPECT_EQ(gpdf_doc_encryption(doc, &e), GPDF_OK);
    return e;
  }
  /** The codes of the diagnostics, to compare one failure with another. */
  string reported() const {
    const GPDF_Diagnostics * d = gpdf_doc_diagnostics(doc);
    string out;
    for (size_t i = 0; i < gpdf_diagnostics_count(d); i++) {
      out += std::to_string(gpdf_diagnostics_get(d, i)->code) + " ";
    }
    return out;
  }
};

/** The first page's content, decoded. */
string page_text(GPDF_Doc * doc) {
  GPDF_Page page = {};
  const GPDF_Object * object = nullptr;
  const GPDF_Object * stream = nullptr;
  GPDF_Decoded data = {};
  if (gpdf_doc_page(doc, 0, &page) != GPDF_OK ||
      gpdf_doc_resolve(doc, page.ref, &object) != GPDF_OK ||
      gpdf_doc_dictionary_get(doc, object, "Contents", &stream) != GPDF_OK) {
    return "";
  }
  if (gpdf_array_get(stream, 0) &&
      gpdf_doc_get(doc, gpdf_array_get(stream, 0), &stream) != GPDF_OK) {
    return "";
  }
  if (gpdf_doc_stream_decode(doc, stream, &data) != GPDF_OK) {
    return "";
  }
  string out(reinterpret_cast<const char *>(data.data), data.length);
  gpdf_decoded_clear(&data, nullptr);
  return out;
}

struct Vector {
  const char * name;
  const char * who;
  unsigned version, bits;
  GPDF_CryptMethod method;
  bool clear_metadata, weak;
};

const Vector VECTORS[] = {
    {"ph-s3-rc4-40", "alice", 1, 40, GPDF_CRYPT_RC4, false, true},
    {"ph-s4-rc4-128", "alice", 2, 128, GPDF_CRYPT_RC4, false, true},
    {"ph-s5-rc4-128", "alice", 4, 128, GPDF_CRYPT_RC4, false, true},
    {"ph-s5-aes-128", "alice", 4, 128, GPDF_CRYPT_AES_128, false, true},
    {"ph-aes-256", "alice", 5, 256, GPDF_CRYPT_AES_256, false, false},
    {"ph-aes-256-clear-metadata", "alice", 5, 256, GPDF_CRYPT_AES_256, true,
        false},
    {"ph-ecdh", "carol", 5, 256, GPDF_CRYPT_AES_256, false, false},
};

string vector_file(const string & name) {
  return contents("pubsec/" + name + ".pdf");
}

const char * const PEER_TEXT = "the text the recipients read";

GPDF_Result save(GPDF_Doc * doc, const GPDF_SaveOptions & options,
    string & out) {
  uint8_t * data = nullptr;
  size_t length = 0;
  GPDF_Result r = gpdf_doc_save_to_memory(doc, &options, &data, &length);
  out.clear();
  if (r == GPDF_OK) {
    out.assign(reinterpret_cast<char *>(data), length);
    free(data);
  }
  return r;
}

/** The plain file encrypted to these. */
GPDF_Result encrypt(const std::vector<GPDF_Recipient> & to, string & out,
    bool leave_metadata = false, bool oaep = false) {
  Opened plain(contents("crypt/plain.pdf"));
  GPDF_EncryptOptions e = {};
  e.recipients = to.data();
  e.recipient_count = to.size();
  e.leave_metadata = leave_metadata;
  e.oaep = oaep;
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e;
  return save(plain.doc, options, out);
}

/** One byte of the first recipient's message changed, `back` from its end. */
string altered(string bytes, size_t back) {
  const size_t at = bytes.find('<', bytes.find("/Recipients"));
  const size_t end = bytes.find('>', at);
  EXPECT_NE(end, string::npos);
  char & c = bytes[end - back];
  c = c == '0' ? '1' : '0';
  return bytes;
}

} // namespace

TEST(PubSec, FilesOfOtherWritersOpenForTheirRecipient) {
  for (const Vector & v : VECTORS) {
    SCOPED_TRACE(v.name);
    const Who who(v.who);
    const string bytes = vector_file(v.name);
    ASSERT_FALSE(holds(bytes, PEER_TEXT));
    Opened o(bytes, &who);
    ASSERT_EQ(o.result, GPDF_OK);
    EXPECT_FALSE(gpdf_doc_is_locked(o.doc));
    const GPDF_Encryption e = o.how();
    EXPECT_TRUE(e.public_key);
    EXPECT_TRUE(e.unlocked);
    EXPECT_TRUE(e.owner);
    EXPECT_EQ(e.revision, 0u);
    EXPECT_EQ(e.version, v.version);
    EXPECT_EQ(e.key_bits, v.bits);
    EXPECT_EQ(e.streams, v.method);
    EXPECT_EQ(e.strings, v.method);
    EXPECT_EQ(e.encrypt_metadata, !v.clear_metadata);
    EXPECT_EQ(e.weak, v.weak);
    EXPECT_EQ(e.permissions, (uint32_t)GPDF_PERMIT_ALL);
    EXPECT_TRUE(holds(page_text(o.doc), PEER_TEXT));
  }
}

TEST(PubSec, AnRc2MessageIsReadAndMarksTheDocumentWeak) {
  const Who alice("alice");
  const Who bob("bob");
  for (auto [name, who] : {std::pair{"pb-rc2", &alice},
           std::pair{"pb-rc2", &bob}, std::pair{"pb-rc2-aes128", &alice},
           std::pair{"pb-rc2-aes128", &bob}}) {
    SCOPED_TRACE(name);
    Opened o(vector_file(name), who);
    ASSERT_EQ(o.result, GPDF_OK);
    ASSERT_FALSE(gpdf_doc_is_locked(o.doc));
    const GPDF_Encryption e = o.how();
    EXPECT_TRUE(e.weak);
    EXPECT_FALSE(e.owner);
    EXPECT_EQ((e.permissions & GPDF_PERMIT_PRINT) != 0, who == &alice);
    EXPECT_TRUE(holds(page_text(o.doc), "The secret text."));
  }
}

TEST(PubSec, WhatOpensNothingSaysOneThing) {
  const Who alice("alice");
  const Who stranger("bob");
  const Who wrong_key("alice", "bob");
  const string bytes = vector_file("ph-aes-256");

  Opened locked(bytes);
  ASSERT_EQ(locked.result, GPDF_OK);
  EXPECT_TRUE(gpdf_doc_is_locked(locked.doc));
  EXPECT_FALSE(locked.how().unlocked);
  EXPECT_EQ(locked.how().permissions, 0u);
  EXPECT_EQ(gpdf_doc_authenticate(locked.doc, "", 0), GPDF_ERR_MISMATCH);
  const string expected = locked.reported();

  EXPECT_EQ(locked.authenticate(stranger), GPDF_ERR_MISMATCH);
  EXPECT_EQ(locked.authenticate(wrong_key), GPDF_ERR_MISMATCH);
  EXPECT_EQ(locked.reported(), expected);
  EXPECT_TRUE(gpdf_doc_is_locked(locked.doc));
  EXPECT_EQ(locked.authenticate(alice), GPDF_OK);
  EXPECT_TRUE(holds(page_text(locked.doc), PEER_TEXT));

  /* The same of a message altered in its content, its key or its name. */
  for (size_t back : {1u, 2u, 33u, 300u}) {
    SCOPED_TRACE(back);
    Opened o(altered(bytes, back), &alice);
    ASSERT_EQ(o.result, GPDF_OK);
    EXPECT_EQ(o.authenticate(alice), GPDF_ERR_MISMATCH);
    EXPECT_TRUE(gpdf_doc_is_locked(o.doc));
    EXPECT_EQ(o.reported(), expected);
  }

  /* A document with passwords has no use for a credential. */
  Opened standard(contents("crypt/r6.pdf"));
  EXPECT_EQ(standard.authenticate(alice), GPDF_ERR_MISMATCH);
  Opened with(contents("crypt/r6-empty-user.pdf"), &alice);
  ASSERT_EQ(with.result, GPDF_OK);
  EXPECT_FALSE(gpdf_doc_is_locked(with.doc));
}

TEST(PubSec, EachRecipientHasItsOwnPermissions) {
  const Who alice("alice");
  const Who bob("bob");
  const Who carol("carol");
  Opened plain(contents("crypt/plain.pdf"));
  const string expected = page_text(plain.doc);
  for (bool clear : {false, true}) {
    for (bool oaep : {false, true}) {
      SCOPED_TRACE(string(clear ? "clear " : "") + (oaep ? "oaep" : ""));
      string out;
      ASSERT_EQ(encrypt({alice.recipient(GPDF_PERMIT_ALL, true),
                            bob.recipient(GPDF_PERMIT_COPY),
                            carol.recipient(GPDF_PERMIT_COPY)},
                    out, clear, oaep),
          GPDF_OK);
      EXPECT_FALSE(holds(out, "A title"));
      EXPECT_EQ(holds(out, "application/pdf"), clear);
      EXPECT_TRUE(holds(out, "%PDF-1.7"));
      EXPECT_TRUE(holds(out, "/adbe.pkcs7.s5"));
      for (const Who * who : {&alice, &bob, &carol}) {
        Opened o(out, who);
        ASSERT_EQ(o.result, GPDF_OK);
        ASSERT_FALSE(gpdf_doc_is_locked(o.doc));
        const GPDF_Encryption e = o.how();
        EXPECT_EQ(e.version, 5u);
        EXPECT_EQ(e.streams, GPDF_CRYPT_AES_256);
        EXPECT_EQ(e.encrypt_metadata, !clear);
        EXPECT_FALSE(e.weak);
        EXPECT_EQ(e.owner, who == &alice);
        EXPECT_EQ(e.permissions,
            (uint32_t)(who == &alice ? GPDF_PERMIT_ALL : GPDF_PERMIT_COPY));
        EXPECT_EQ(page_text(o.doc), expected);
        GPDF_Metadata info = {};
        ASSERT_EQ(gpdf_doc_info(o.doc, &info), GPDF_OK);
        EXPECT_EQ(text(info.values[GPDF_INFO_TITLE]), "A title");
      }
    }
  }
}

TEST(PubSec, AttachmentsAloneLeaveTheDocumentOpen) {
  const Who alice("alice");
  const GPDF_Recipient to = alice.recipient(0);
  Opened plain(contents("crypt/plain.pdf"));
  GPDF_EncryptOptions e = {};
  e.recipients = &to;
  e.recipient_count = 1;
  e.attachments_only = true;
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e;
  string out;
  ASSERT_EQ(save(plain.doc, options, out), GPDF_OK);
  EXPECT_FALSE(holds(out, "The attached bytes"));

  Opened without(out);
  EXPECT_FALSE(gpdf_doc_is_locked(without.doc));
  GPDF_Decoded data = {};
  EXPECT_EQ(
      gpdf_doc_attachment_data(without.doc, 0, &data), GPDF_ERR_MISMATCH);
  ASSERT_EQ(without.authenticate(alice), GPDF_OK);
  ASSERT_EQ(gpdf_doc_attachment_data(without.doc, 0, &data), GPDF_OK);
  EXPECT_EQ(string(reinterpret_cast<const char *>(data.data), data.length)
                .substr(0, 19),
      "The attached bytes.");
  gpdf_decoded_clear(&data, nullptr);
}

TEST(PubSec, ASavedDocumentKeepsItsRecipients) {
  const Who alice("alice");
  for (const char * name : {"ph-s4-rc4-128", "ph-aes-256"}) {
    SCOPED_TRACE(name);
    const bool weak = string(name) == "ph-s4-rc4-128";
    for (GPDF_SaveMode mode : {GPDF_SAVE_REWRITE, GPDF_SAVE_APPEND}) {
      const string bytes = vector_file(name);
      Opened o(bytes, &alice);
      GPDF_Metadata values = {};
      values.values[GPDF_INFO_SUBJECT] = "A new subject";
      ASSERT_EQ(gpdf_doc_set_metadata(
                    o.doc, &values, 1u << GPDF_INFO_SUBJECT),
          GPDF_OK);
      GPDF_SaveOptions options = {};
      options.mode = mode;
      string out;
      if (weak) {
        EXPECT_EQ(save(o.doc, options, out), GPDF_ERR_UNSUPPORTED);
        options.keep_weak_encryption = true;
      }
      ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
      EXPECT_FALSE(holds(out, "A new subject"));
      Opened again(out, &alice);
      ASSERT_EQ(again.result, GPDF_OK);
      GPDF_Metadata info = {};
      ASSERT_EQ(gpdf_doc_info(again.doc, &info), GPDF_OK);
      EXPECT_EQ(text(info.values[GPDF_INFO_SUBJECT]), "A new subject");
      EXPECT_TRUE(holds(page_text(again.doc), PEER_TEXT));
    }
    /* Without a key there is nothing to write. */
    Opened locked(vector_file(name));
    string out;
    EXPECT_EQ(save(locked.doc, GPDF_SaveOptions{}, out), GPDF_ERR_MISMATCH);
  }
}

TEST(PubSec, ADictionaryNotUnderstoodIsLocked) {
  const Who alice("alice");
  const std::pair<const char *, const char *> changes[] = {
      {"/adbe.pkcs7.s5", "/adbe.pkcs7.s9"},
      {"/V 5", "/V 3"},
      {"/Recipients", "/Recipienta"},
      {"/CFM /AESV3", "/CFM /AESV2"},
      {"/CF <<", "/CG <<"},
  };
  for (const auto & change : changes) {
    SCOPED_TRACE(change.second);
    string bytes = vector_file("ph-aes-256");
    const size_t at = bytes.find(change.first);
    ASSERT_NE(at, string::npos);
    bytes.replace(at, strlen(change.first), change.second);
    Opened o(bytes, &alice);
    ASSERT_EQ(o.result, GPDF_OK);
    EXPECT_TRUE(gpdf_doc_is_locked(o.doc));
    EXPECT_EQ(o.authenticate(alice), GPDF_ERR_UNSUPPORTED);
    GPDF_Encryption e = {};
    EXPECT_EQ(gpdf_doc_encryption(o.doc, &e), GPDF_ERR_UNSUPPORTED);
  }
}

TEST(PubSec, BadArgumentsAreRefused) {
  const Who alice("alice");
  const Who bob("bob");
  GPDF_Credential credential = alice.credential();
  Opened o(vector_file("ph-aes-256"));
  EXPECT_EQ(gpdf_doc_authenticate_credential(o.doc, nullptr),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_authenticate_credential(nullptr, &credential),
      GPDF_ERR_INVALID);
  credential.key = nullptr;
  EXPECT_EQ(gpdf_doc_authenticate_credential(o.doc, &credential),
      GPDF_ERR_INVALID);
  GPDF_LoadOptions load = {};
  load.credential = &credential;
  GPDF_Doc * doc = nullptr;
  EXPECT_EQ(gpdf_doc_load(nullptr, o.source, &load, &doc), GPDF_ERR_INVALID);
  credential = alice.credential();
  credential.certificate_length = 0;
  EXPECT_EQ(gpdf_doc_authenticate_credential(o.doc, &credential),
      GPDF_ERR_INVALID);
  Opened plain(contents("crypt/plain.pdf"));
  EXPECT_EQ(plain.authenticate(alice), GPDF_ERR_INVALID);

  string out;
  /* One certificate, one set of permissions. */
  EXPECT_EQ(encrypt({alice.recipient(0), alice.recipient(GPDF_PERMIT_ALL)},
                out),
      GPDF_ERR_INVALID);
  EXPECT_EQ(encrypt({{"not one", 7, 0, false}}, out), GPDF_ERR_INVALID);
  EXPECT_EQ(encrypt({{nullptr, 7, 0, false}}, out), GPDF_ERR_INVALID);
  EXPECT_TRUE(out.empty());

  const GPDF_Recipient to = bob.recipient(0);
  for (int which = 0; which < 3; which++) {
    GPDF_EncryptOptions e = {};
    e.recipients = &to;
    e.recipient_count = 1;
    if (which == 0) {
      e.user_password = "x";
      e.user_password_length = 1;
    } else if (which == 1) {
      e.owner_password = "x";
      e.owner_password_length = 1;
    } else {
      e.permissions = GPDF_PERMIT_PRINT;
    }
    GPDF_SaveOptions options = {};
    options.encryption = GPDF_ENCRYPTION_SET;
    options.encrypt = &e;
    EXPECT_EQ(save(plain.doc, options, out), GPDF_ERR_INVALID) << which;
  }
}

TEST(PubSec, EveryAllocationThatFailsIsSurvived) {
  const Who alice("alice");
  const Who bob("bob");
  const string bytes = vector_file("ph-aes-256");
  const GPDF_Recipient to[2] = {
      alice.recipient(0), bob.recipient(GPDF_PERMIT_ALL)};
  for (size_t at = 0;; at++) {
    Failing failing;
    failing.left = at;
    {
      Opened o(bytes, &alice, &failing.allocator);
      if (o.result == GPDF_OK && !gpdf_doc_is_locked(o.doc)) {
        GPDF_EncryptOptions e = {};
        e.recipients = to;
        e.recipient_count = 2;
        GPDF_SaveOptions options = {};
        options.encryption = GPDF_ENCRYPTION_SET;
        options.encrypt = &e;
        uint8_t * data = nullptr;
        size_t length = 0;
        const GPDF_Result r =
            gpdf_doc_save_to_memory(o.doc, &options, &data, &length);
        failing.allocator.free_fn(failing.allocator.ctx, data);
        EXPECT_TRUE(r == GPDF_OK || r == GPDF_ERR_OOM) << at << " " << r;
      } else {
        EXPECT_TRUE(o.result == GPDF_ERR_OOM) << at << " " << o.result;
      }
    }
    EXPECT_EQ(failing.live, 0u) << at;
    if (!failing.failed) {
      break;
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
