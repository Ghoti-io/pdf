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
 * The standard security handler: files qpdf encrypted in every revision
 * (tests/data/crypt, from tools/crypt/make_vectors.py) open and say what the
 * plain one says, wrong passwords open nothing, and what is written encrypted
 * reads back.
 */

#include "../failing.hpp"
#include "../files.hpp"

#include <cstring>
#include <fstream>
#include <sstream>

using namespace files;

namespace {

string vector_file(const string & name) {
  std::ifstream in("tests/data/crypt/" + name + ".pdf", std::ios::binary);
  EXPECT_TRUE(in.good()) << name;
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

/** A document loaded with a password; NULL for none given. */
struct Opened {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  GPDF_Result result = GPDF_ERR_INTERNAL;
  string bytes;

  explicit Opened(const string & content, const char * password = nullptr,
      bool strict = false, const GPDF_Allocator * allocator = nullptr)
      : bytes(content) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    GPDF_LoadOptions options = {};
    options.password = password;
    options.password_length = password ? strlen(password) : 0;
    options.strict = strict;
    result = gpdf_doc_load(allocator, source, &options, &doc);
  }
  Opened(const Opened &) = delete;
  ~Opened() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }
  GPDF_Result authenticate(const char * password) {
    return gpdf_doc_authenticate(doc, password, strlen(password));
  }
  bool reported(GPDF_DiagnosticCode code) const {
    const GPDF_Diagnostics * d = gpdf_doc_diagnostics(doc);
    for (size_t i = 0; i < gpdf_diagnostics_count(d); i++) {
      if (gpdf_diagnostics_get(d, i)->code == code) {
        return true;
      }
    }
    return false;
  }
};

/** What the document says, to compare one reading with another. */
string said(GPDF_Doc * doc) {
  string out;
  GPDF_Metadata info = {};
  GPDF_Metadata xmp = {};
  EXPECT_EQ(gpdf_doc_info(doc, &info), GPDF_OK);
  out += text(info.values[GPDF_INFO_TITLE]) + "|" +
      text(info.values[GPDF_INFO_AUTHOR]) + "|";
  EXPECT_EQ(gpdf_doc_xmp(doc, &xmp), GPDF_OK);
  out += "|";
  size_t pages = 0;
  EXPECT_EQ(gpdf_doc_page_count(doc, &pages), GPDF_OK);
  out += std::to_string(pages) + "|";
  if (pages) {
    GPDF_Page page = {};
    EXPECT_EQ(gpdf_doc_page(doc, 0, &page), GPDF_OK);
    const GPDF_Object * object = nullptr;
    const GPDF_Object * contents = nullptr;
    EXPECT_EQ(gpdf_doc_resolve(doc, page.ref, &object), GPDF_OK);
    EXPECT_EQ(gpdf_doc_dictionary_get(doc, object, "Contents", &contents),
        GPDF_OK);
    GPDF_Decoded data = {};
    EXPECT_EQ(gpdf_doc_stream_decode(doc, contents, &data), GPDF_OK);
    out.append(reinterpret_cast<const char *>(data.data), data.length);
    gpdf_decoded_clear(&data, nullptr);
  }
  size_t files_ = 0;
  EXPECT_EQ(gpdf_doc_attachment_count(doc, &files_), GPDF_OK);
  for (size_t i = 0; i < files_; i++) {
    GPDF_Attachment a = {};
    GPDF_Decoded data = {};
    EXPECT_EQ(gpdf_doc_attachment(doc, i, &a), GPDF_OK);
    EXPECT_EQ(gpdf_doc_attachment_data(doc, i, &data), GPDF_OK);
    out += "|" + text(a.name) + "=" +
        string(reinterpret_cast<const char *>(data.data), data.length);
    gpdf_decoded_clear(&data, nullptr);
  }
  return out;
}

string plain_says() {
  Opened plain(vector_file("plain"));
  return said(plain.doc);
}

/** Random bytes that are the same from one run to the next. */
GPDF_Result counting(void * context, void * out, size_t n) {
  uint8_t * next = static_cast<uint8_t *>(context);
  uint8_t * bytes = static_cast<uint8_t *>(out);
  for (size_t i = 0; i < n; i++) {
    bytes[i] = (*next)++;
  }
  return GPDF_OK;
}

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

GPDF_EncryptOptions passwords(const char * user, const char * owner) {
  GPDF_EncryptOptions o = {};
  o.user_password = user;
  o.user_password_length = strlen(user);
  o.owner_password = owner;
  o.owner_password_length = strlen(owner);
  o.permissions = GPDF_PERMIT_PRINT | GPDF_PERMIT_COPY;
  return o;
}

struct Vector {
  const char * name;
  const char * user;
  unsigned version, revision, bits;
  GPDF_CryptMethod method;
  bool clear_metadata;
};

const Vector VECTORS[] = {
    {"r2-40", "user pw", 1, 2, 40, GPDF_CRYPT_RC4, false},
    {"r3-128", "user pw", 2, 3, 128, GPDF_CRYPT_RC4, false},
    {"r4-rc4", "user pw", 4, 4, 128, GPDF_CRYPT_RC4, false},
    {"r4-aes", "user pw", 4, 4, 128, GPDF_CRYPT_AES_128, false},
    {"r4-clear-metadata", "user pw", 4, 4, 128, GPDF_CRYPT_AES_128, true},
    {"r5", "user pw", 5, 5, 256, GPDF_CRYPT_AES_256, false},
    {"r6", "user pw", 5, 6, 256, GPDF_CRYPT_AES_256, false},
    {"r6-clear-metadata", "user pw", 5, 6, 256, GPDF_CRYPT_AES_256, true},
    {"r6-empty-user", "", 5, 6, 256, GPDF_CRYPT_AES_256, false},
    {"r3-accented", "caf\xC3\xA9", 2, 3, 128, GPDF_CRYPT_RC4, false},
    {"r6-accented", "caf\xC3\xA9", 5, 6, 256, GPDF_CRYPT_AES_256, false},
    /* Its hash runs to the last round the rule allows it. */
    {"r6-long-hash", "user pw", 5, 6, 256, GPDF_CRYPT_AES_256, false},
};

} // namespace

TEST(Crypt, EveryRevisionOpensWithEitherPasswordAndReadsAsThePlainFile) {
  const string expected = plain_says();
  ASSERT_TRUE(holds(expected, "A title"));
  ASSERT_TRUE(holds(expected, "The secret text."));
  ASSERT_TRUE(holds(expected, "note.txt=The attached bytes."));
  for (const Vector & v : VECTORS) {
    for (bool owner : {false, true}) {
      SCOPED_TRACE(string(v.name) + (owner ? " owner" : " user"));
      const string bytes = vector_file(v.name);
      ASSERT_FALSE(holds(bytes, "A title"));
      Opened o(bytes, owner ? "owner pw" : v.user);
      ASSERT_EQ(o.result, GPDF_OK);
      EXPECT_TRUE(gpdf_doc_is_encrypted(o.doc));
      EXPECT_FALSE(gpdf_doc_is_locked(o.doc));
      GPDF_Encryption e = {};
      ASSERT_EQ(gpdf_doc_encryption(o.doc, &e), GPDF_OK);
      EXPECT_EQ(e.version, v.version);
      EXPECT_EQ(e.revision, v.revision);
      EXPECT_EQ(e.key_bits, v.bits);
      EXPECT_EQ(e.streams, v.method);
      EXPECT_EQ(e.strings, v.method);
      EXPECT_EQ(e.attachments, v.method);
      EXPECT_EQ(e.encrypt_metadata, !v.clear_metadata);
      EXPECT_TRUE(e.unlocked);
      EXPECT_EQ(e.owner, owner);
      EXPECT_EQ(e.weak, v.revision < 6);
      EXPECT_EQ(said(o.doc), expected);
      EXPECT_FALSE(gpdf_doc_is_repaired(o.doc));
      EXPECT_FALSE(o.reported(GPDF_DIAG_DECRYPT));
      EXPECT_FALSE(o.reported(GPDF_DIAG_PERMISSIONS));
    }
  }
}

TEST(Crypt, AWrongPasswordOpensNothingAndTheRightOneThenDoes) {
  const string expected = plain_says();
  for (const Vector & v : VECTORS) {
    if (!*v.user) {
      continue;
    }
    SCOPED_TRACE(v.name);
    const string bytes = vector_file(v.name);
    for (const char * wrong : {"", "User pw", "user pw ", "owner"}) {
      Opened o(bytes, wrong);
      ASSERT_EQ(o.result, GPDF_OK) << wrong;
      EXPECT_TRUE(gpdf_doc_is_locked(o.doc)) << wrong;
    }
    Opened o(bytes, "nothing like it");
    ASSERT_EQ(o.result, GPDF_OK);
    size_t pages = 0;
    size_t attached = 0;
    GPDF_Metadata info = {};
    /* Page objects written by themselves can be counted while locked. */
    EXPECT_EQ(gpdf_doc_page_count(o.doc, &pages),
        string(v.name) == "r3-128" ? GPDF_OK : GPDF_ERR_MISMATCH);
    EXPECT_EQ(gpdf_doc_info(o.doc, &info), GPDF_ERR_MISMATCH);
    EXPECT_EQ(
        gpdf_doc_attachment_count(o.doc, &attached), GPDF_ERR_MISMATCH);
    EXPECT_EQ(gpdf_doc_sanitize(o.doc, GPDF_SANITIZE_ALL),
        GPDF_ERR_MISMATCH);
    GPDF_SaveOptions remove = {};
    remove.mode = GPDF_SAVE_REWRITE;
    remove.encryption = GPDF_ENCRYPTION_REMOVE;
    string out;
    EXPECT_EQ(save(o.doc, remove, out), GPDF_ERR_MISMATCH);
    EXPECT_TRUE(o.reported(GPDF_DIAG_ENCRYPTED));
    GPDF_Encryption e = {};
    ASSERT_EQ(gpdf_doc_encryption(o.doc, &e), GPDF_OK);
    EXPECT_FALSE(e.unlocked);
    EXPECT_EQ(o.authenticate("still not"), GPDF_ERR_MISMATCH);
    EXPECT_TRUE(gpdf_doc_is_locked(o.doc));
    ASSERT_EQ(o.authenticate(v.user), GPDF_OK);
    EXPECT_FALSE(gpdf_doc_is_locked(o.doc));
    EXPECT_EQ(said(o.doc), expected);
    /* The owner's password may still be given; a wrong one changes nothing. */
    EXPECT_EQ(o.authenticate("still not"), GPDF_ERR_MISMATCH);
    EXPECT_FALSE(gpdf_doc_is_locked(o.doc));
    ASSERT_EQ(o.authenticate("owner pw"), GPDF_OK);
    ASSERT_EQ(gpdf_doc_encryption(o.doc, &e), GPDF_OK);
    EXPECT_TRUE(e.owner);
  }
}

TEST(Crypt, PermissionsAreReportedAndNotEnforced) {
  Opened o(vector_file("r6-empty-user"));
  GPDF_Encryption e = {};
  ASSERT_EQ(gpdf_doc_encryption(o.doc, &e), GPDF_OK);
  EXPECT_EQ(e.permissions & GPDF_PERMIT_PRINT, 0u);
  EXPECT_EQ(e.permissions & GPDF_PERMIT_PRINT_HIGH, 0u);
  EXPECT_NE(e.permissions & GPDF_PERMIT_COPY, 0u);
  EXPECT_TRUE(holds(said(o.doc), "The secret text."));
}

TEST(Crypt, KeepingAWeakMethodHasToBeAskedFor) {
  const string expected = plain_says();
  for (const Vector & v : VECTORS) {
    SCOPED_TRACE(v.name);
    for (GPDF_Structure structure :
        {GPDF_STRUCTURE_TABLE, GPDF_STRUCTURE_STREAMS}) {
      Opened o(vector_file(v.name), v.user);
      GPDF_SaveOptions options = {};
      options.mode = GPDF_SAVE_REWRITE;
      options.structure = structure;
      options.compress_streams = true;
      string out;
      if (v.revision < 6) {
        EXPECT_EQ(save(o.doc, options, out), GPDF_ERR_UNSUPPORTED);
        EXPECT_TRUE(o.reported(GPDF_DIAG_SAVE_WEAK));
        options.keep_weak_encryption = true;
      }
      ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
      EXPECT_FALSE(holds(out, "A title"));
      EXPECT_TRUE(holds(out, "/Encrypt"));
      Opened again(out, v.user, true);
      ASSERT_EQ(again.result, GPDF_OK);
      GPDF_Encryption e = {};
      ASSERT_EQ(gpdf_doc_encryption(again.doc, &e), GPDF_OK);
      EXPECT_TRUE(e.unlocked);
      EXPECT_EQ(e.revision, v.revision);
      EXPECT_EQ(said(again.doc), expected);
      EXPECT_FALSE(again.reported(GPDF_DIAG_DECRYPT));
      Opened owner(out, "owner pw", true);
      EXPECT_FALSE(gpdf_doc_is_locked(owner.doc));
    }
  }
}

TEST(Crypt, ARewriteCanTakeEncryptionAway) {
  const string expected = plain_says();
  for (const Vector & v : VECTORS) {
    SCOPED_TRACE(v.name);
    Opened o(vector_file(v.name), v.user);
    GPDF_SaveOptions options = {};
    options.mode = GPDF_SAVE_REWRITE;
    options.encryption = GPDF_ENCRYPTION_REMOVE;
    string out;
    ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
    EXPECT_FALSE(holds(out, "/Encrypt"));
    Opened again(out, nullptr, true);
    ASSERT_EQ(again.result, GPDF_OK);
    EXPECT_FALSE(gpdf_doc_is_encrypted(again.doc));
    EXPECT_EQ(said(again.doc), expected);
  }
}

TEST(Crypt, APlainDocumentIsEncryptedByRevisionSix) {
  const string expected = plain_says();
  for (bool clear_metadata : {false, true}) {
    for (GPDF_Structure structure :
        {GPDF_STRUCTURE_TABLE, GPDF_STRUCTURE_STREAMS}) {
      Opened o(vector_file("plain"));
      GPDF_EncryptOptions e_options = passwords("open sesame", "the owner");
      e_options.leave_metadata = clear_metadata;
      uint8_t next = 0;
      GPDF_SaveOptions options = {};
      options.structure = structure;
      options.encryption = GPDF_ENCRYPTION_SET;
      options.encrypt = &e_options;
      options.random = counting;
      options.random_context = &next;
      string out;
      ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
      EXPECT_FALSE(holds(out, "A title"));
      EXPECT_EQ(holds(out, "application/pdf"), clear_metadata);
      EXPECT_TRUE(holds(out, "%PDF-1.7"));

      /* The same randomness gives the same file. */
      uint8_t again_next = 0;
      options.random_context = &again_next;
      string twice;
      ASSERT_EQ(save(o.doc, options, twice), GPDF_OK);
      EXPECT_EQ(out, twice);

      Opened locked(out);
      EXPECT_TRUE(gpdf_doc_is_locked(locked.doc));
      for (const char * password : {"open sesame", "the owner"}) {
        Opened opened(out, password, true);
        ASSERT_EQ(opened.result, GPDF_OK);
        GPDF_Encryption e = {};
        ASSERT_EQ(gpdf_doc_encryption(opened.doc, &e), GPDF_OK);
        EXPECT_TRUE(e.unlocked);
        EXPECT_EQ(e.owner, string(password) == "the owner");
        EXPECT_EQ(e.revision, 6u);
        EXPECT_EQ(e.streams, GPDF_CRYPT_AES_256);
        EXPECT_EQ(e.encrypt_metadata, !clear_metadata);
        EXPECT_EQ(e.permissions,
            (uint32_t)(GPDF_PERMIT_PRINT | GPDF_PERMIT_COPY));
        EXPECT_EQ(said(opened.doc), expected);
        EXPECT_FALSE(opened.reported(GPDF_DIAG_PERMISSIONS));
        const GPDF_Object * root = nullptr;
        const GPDF_Object * found = gpdf_dictionary_find(
            gpdf_doc_trailer(opened.doc), "Root");
        ASSERT_EQ(gpdf_doc_get(opened.doc, found, &root), GPDF_OK);
        EXPECT_NE(gpdf_dictionary_find(root, "Extensions"), nullptr);
      }
    }
  }
}

TEST(Crypt, WithoutAnOwnerPasswordTheUsersIsTheOwners) {
  Opened o(vector_file("plain"));
  GPDF_EncryptOptions e_options = passwords("only", "");
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e_options;
  string out;
  ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
  Opened opened(out, "only");
  GPDF_Encryption e = {};
  ASSERT_EQ(gpdf_doc_encryption(opened.doc, &e), GPDF_OK);
  EXPECT_TRUE(e.unlocked);
  EXPECT_TRUE(e.owner);
  Opened empty(out);
  EXPECT_TRUE(gpdf_doc_is_locked(empty.doc));
}

TEST(Crypt, AttachmentsAloneLeaveTheDocumentOpen) {
  const string expected = plain_says();
  Opened o(vector_file("plain"));
  GPDF_EncryptOptions e_options = passwords("key", "");
  e_options.attachments_only = true;
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e_options;
  string out;
  ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
  EXPECT_FALSE(holds(out, "The attached bytes"));

  Opened without(out);
  ASSERT_EQ(without.result, GPDF_OK);
  EXPECT_FALSE(gpdf_doc_is_locked(without.doc));
  GPDF_Metadata info = {};
  ASSERT_EQ(gpdf_doc_info(without.doc, &info), GPDF_OK);
  EXPECT_EQ(text(info.values[GPDF_INFO_TITLE]), "A title");
  GPDF_Decoded data = {};
  EXPECT_EQ(gpdf_doc_attachment_data(without.doc, 0, &data),
      GPDF_ERR_MISMATCH);
  /* The rest can be saved, the attachment's bytes carried as they are. */
  for (GPDF_SaveMode mode : {GPDF_SAVE_REWRITE, GPDF_SAVE_APPEND}) {
    GPDF_SaveOptions keep = {};
    keep.mode = mode;
    keep.compress_streams = true;
    string kept;
    ASSERT_EQ(save(without.doc, keep, kept), GPDF_OK);
    EXPECT_FALSE(holds(kept, "The attached bytes"));
    Opened again(kept);
    ASSERT_EQ(again.authenticate("key"), GPDF_OK);
    EXPECT_EQ(said(again.doc), expected);
  }
  GPDF_SaveOptions remove = {};
  remove.encryption = GPDF_ENCRYPTION_REMOVE;
  string none;
  EXPECT_EQ(save(without.doc, remove, none), GPDF_ERR_MISMATCH);
  EXPECT_TRUE(none.empty());

  ASSERT_EQ(without.authenticate("key"), GPDF_OK);
  EXPECT_EQ(said(without.doc), expected);
}

TEST(Crypt, AnIncrementalSaveContinuesTheFilesEncryption) {
  for (const char * name : {"r4-aes", "r6"}) {
    SCOPED_TRACE(name);
    const string bytes = vector_file(name);
    Opened o(bytes, "user pw");
    GPDF_Metadata values = {};
    values.values[GPDF_INFO_SUBJECT] = "A new subject";
    ASSERT_EQ(gpdf_doc_set_metadata(
                  o.doc, &values, 1u << GPDF_INFO_SUBJECT),
        GPDF_OK);
    GPDF_SaveOptions options = {};
    options.mode = GPDF_SAVE_APPEND;
    string out;
    if (string(name) == "r4-aes") {
      EXPECT_EQ(save(o.doc, options, out), GPDF_ERR_UNSUPPORTED);
      EXPECT_TRUE(o.reported(GPDF_DIAG_SAVE_WEAK));
      options.keep_weak_encryption = true;
    }
    ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
    EXPECT_EQ(out.compare(0, bytes.size(), bytes), 0);
    EXPECT_FALSE(holds(out, "A new subject"));
    Opened again(out, "user pw", true);
    GPDF_Metadata info = {};
    ASSERT_EQ(gpdf_doc_info(again.doc, &info), GPDF_OK);
    EXPECT_EQ(text(info.values[GPDF_INFO_SUBJECT]), "A new subject");
    EXPECT_EQ(text(info.values[GPDF_INFO_TITLE]), "A title");
    GPDF_Metadata xmp = {};
    ASSERT_EQ(gpdf_doc_xmp(again.doc, &xmp), GPDF_OK);
    EXPECT_EQ(text(xmp.values[GPDF_INFO_SUBJECT]), "A new subject");
    EXPECT_FALSE(again.reported(GPDF_DIAG_DECRYPT));

    for (GPDF_EncryptionMode mode :
        {GPDF_ENCRYPTION_REMOVE, GPDF_ENCRYPTION_SET}) {
      GPDF_EncryptOptions e_options = passwords("a", "b");
      options.encryption = mode;
      options.encrypt = &e_options;
      EXPECT_EQ(save(again.doc, options, out), GPDF_ERR_UNSUPPORTED);
      EXPECT_TRUE(again.reported(GPDF_DIAG_SAVE_ENCRYPTION));
    }
  }
}

TEST(Crypt, ADamagedEncryptedFileIsRepairedWithThePassword) {
  const string expected = plain_says();
  for (const char * name : {"r2-40", "r4-aes", "r6"}) {
    SCOPED_TRACE(name);
    string bytes = vector_file(name);
    const size_t at = bytes.rfind("startxref");
    ASSERT_NE(at, string::npos);
    bytes.replace(at, 9, "startxxxx");
    Opened o(bytes, "user pw");
    ASSERT_EQ(o.result, GPDF_OK);
    EXPECT_TRUE(gpdf_doc_is_repaired(o.doc));
    EXPECT_EQ(said(o.doc), expected);

    /* Locked, the object streams cannot be seen into until the password. */
    Opened locked(bytes);
    ASSERT_EQ(locked.result, GPDF_OK);
    EXPECT_TRUE(gpdf_doc_is_locked(locked.doc));
    ASSERT_EQ(locked.authenticate("user pw"), GPDF_OK);
    EXPECT_EQ(said(locked.doc), expected);
  }
}

TEST(Crypt, WhatIsNotUnderstoodIsLocked) {
  const string handlers[] = {
      "<</Filter /Adobe.PubSec /V 4 /R 4 /P -4>>",
      "<</Filter /Standard /V 3 /R 3 /P -4 /O (x) /U (x)>>",
      "<</Filter /Standard /V 1 /R 2 /P -4 /O (short) /U (short)>>",
      "<</Filter /Standard /V 2 /R 3 /P -4 /Length 41>>",
      "<</Filter /Standard /R 3>>",
      "(not a dictionary)",
  };
  for (const string & handler : handlers) {
    SCOPED_TRACE(handler);
    Opened o(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE, handler},
        " /Encrypt 4 0 R"));
    ASSERT_EQ(o.result, GPDF_OK);
    EXPECT_TRUE(gpdf_doc_is_encrypted(o.doc));
    EXPECT_TRUE(gpdf_doc_is_locked(o.doc));
    EXPECT_TRUE(o.reported(GPDF_DIAG_SECURITY_HANDLER));
    GPDF_Encryption e = {};
    GPDF_Metadata info = {};
    EXPECT_EQ(gpdf_doc_encryption(o.doc, &e), GPDF_ERR_UNSUPPORTED);
    EXPECT_EQ(o.authenticate("x"), GPDF_ERR_UNSUPPORTED);
    EXPECT_EQ(gpdf_doc_info(o.doc, &info), GPDF_ERR_UNSUPPORTED);
  }
}

TEST(Crypt, BadArgumentsAreRefused) {
  Opened plain(vector_file("plain"));
  GPDF_Encryption e = {};
  EXPECT_FALSE(gpdf_doc_is_locked(plain.doc));
  EXPECT_FALSE(gpdf_doc_is_locked(nullptr));
  EXPECT_EQ(gpdf_doc_encryption(plain.doc, &e), GPDF_ERR_INVALID);
  EXPECT_EQ(plain.authenticate("x"), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_authenticate(nullptr, "x", 1), GPDF_ERR_INVALID);
  Opened o(vector_file("r6"), "user pw");
  EXPECT_EQ(gpdf_doc_encryption(o.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_authenticate(o.doc, nullptr, 3), GPDF_ERR_INVALID);
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  string out;
  EXPECT_EQ(save(o.doc, options, out), GPDF_ERR_INVALID);
  options.encryption = GPDF_ENCRYPTION_COUNT;
  EXPECT_EQ(save(o.doc, options, out), GPDF_ERR_INVALID);
  /* A password SASLprep refuses cannot be stored. */
  GPDF_EncryptOptions bad = passwords("a\x07", "b");
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &bad;
  EXPECT_EQ(save(o.doc, options, out), GPDF_ERR_INVALID);
  bad = passwords("a", "b");
  bad.user_password = nullptr;
  EXPECT_EQ(save(o.doc, options, out), GPDF_ERR_INVALID);
}

TEST(Crypt, ADamagedCiphertextIsReportedAndStrictlyRefused) {
  for (const char * name : {"r4-aes", "r6"}) {
    SCOPED_TRACE(name);
    string bytes = vector_file(name);
    size_t damaged = 0;
    for (size_t at = bytes.find("endstream"); at != string::npos;
         at = bytes.find("endstream", at + 9)) {
      bytes[at - 1] = static_cast<char>(bytes[at - 1] ^ 0x55);
      damaged++;
    }
    ASSERT_GT(damaged, 1u);
    for (bool strict : {false, true}) {
      Opened o(bytes, "user pw", strict);
      bool refused = o.result != GPDF_OK;
      size_t n = 0;
      if (!refused) {
        for (n = 1; n < 30; n++) {
          GPDF_Entry entry = {};
          if (gpdf_doc_entry(o.doc, static_cast<uint32_t>(n), &entry) !=
              GPDF_OK) {
            break;
          }
          const GPDF_Object * object = nullptr;
          GPDF_Result r = gpdf_doc_resolve(o.doc,
              {static_cast<uint32_t>(n), entry.generation}, &object);
          refused = refused || r == GPDF_ERR_CORRUPT;
        }
        EXPECT_TRUE(o.reported(GPDF_DIAG_DECRYPT));
      }
      EXPECT_EQ(refused, strict);
    }
  }
}

TEST(Crypt, PermissionsThatDisagreeWithTheirSealAreReported) {
  string bytes = vector_file("r6");
  const size_t at = bytes.find("/P -");
  ASSERT_NE(at, string::npos);
  bytes[at + 4] = bytes[at + 4] == '1' ? '2' : '1';
  Opened o(bytes, "user pw");
  ASSERT_EQ(o.result, GPDF_OK);
  EXPECT_FALSE(gpdf_doc_is_locked(o.doc));
  EXPECT_TRUE(o.reported(GPDF_DIAG_PERMISSIONS));
  Opened sound(vector_file("r6"), "user pw");
  EXPECT_FALSE(sound.reported(GPDF_DIAG_PERMISSIONS));
}

TEST(Crypt, ASignatureAndAStreamThatOptsOutStayInClear) {
  Opened o(file({
      "<</Type /Catalog /Pages 2 0 R /Sig 4 0 R /Own 5 0 R>>",
      PAGES,
      PAGE,
      "<</Type /Sig /ByteRange [0 0 0 0] /Contents <cafe0001> "
      "/Reason (why)>>",
      stream("/Filter /Crypt /DecodeParms <</Name /Identity>>",
          "not hidden"),
  }));
  ASSERT_EQ(o.result, GPDF_OK);
  GPDF_EncryptOptions e = passwords("a", "b");
  uint8_t next = 1;
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e;
  options.random = counting;
  options.random_context = &next;
  options.structure = GPDF_STRUCTURE_TABLE;
  options.break_signatures = true;
  string out;
  ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
  EXPECT_TRUE(holds(out, "not hidden"));
  EXPECT_TRUE(holds(out, "<cafe0001>") || holds(out, "<CAFE0001>"));
  EXPECT_FALSE(holds(out, "(why)"));

  Opened back(out, "a", true);
  ASSERT_EQ(back.result, GPDF_OK);
  const GPDF_Object * sig = nullptr;
  ASSERT_EQ(gpdf_doc_dictionary_get(back.doc,
                gpdf_doc_trailer(back.doc), "Root", &sig),
      GPDF_OK);
  const GPDF_Object * value = nullptr;
  ASSERT_EQ(gpdf_doc_dictionary_get(back.doc, sig, "Own", &value), GPDF_OK);
  GPDF_Decoded data = {};
  ASSERT_EQ(gpdf_doc_stream_decode(back.doc, value, &data), GPDF_OK);
  EXPECT_EQ(string(reinterpret_cast<const char *>(data.data), data.length),
      "not hidden");
  gpdf_decoded_clear(&data, nullptr);
  EXPECT_FALSE(back.reported(GPDF_DIAG_DECRYPT));
}

TEST(Crypt, APasswordIsTriedPreparedAndAsGiven) {
  /* SASLprep takes a soft hyphen out. */
  Opened o(vector_file("r6"), "user\xC2\xAD pw");
  ASSERT_EQ(o.result, GPDF_OK);
  EXPECT_FALSE(gpdf_doc_is_locked(o.doc));
}

TEST(Crypt, EveryAllocationThatFailsIsSurvived) {
  for (const char * name : {"r3-128", "r4-aes", "r6"}) {
    SCOPED_TRACE(name);
    const string bytes = vector_file(name);
    for (size_t at = 0;; at++) {
      Failing failing;
      failing.left = at;
      {
        Opened o(bytes, "user pw", false, &failing.allocator);
        if (o.result == GPDF_OK && !gpdf_doc_is_locked(o.doc)) {
          GPDF_Metadata info = {};
          (void)gpdf_doc_info(o.doc, &info);
          GPDF_EncryptOptions e = passwords("a", "b");
          GPDF_SaveOptions options = {};
          options.encryption = GPDF_ENCRYPTION_SET;
          options.encrypt = &e;
          uint8_t * data = nullptr;
          size_t length = 0;
          const GPDF_Result r =
              gpdf_doc_save_to_memory(o.doc, &options, &data, &length);
          failing.allocator.free_fn(failing.allocator.ctx, data);
          EXPECT_TRUE(r == GPDF_OK || r == GPDF_ERR_OOM) << r;
        } else {
          EXPECT_TRUE(o.result == GPDF_ERR_OOM || o.result == GPDF_OK)
              << o.result;
        }
      }
      EXPECT_EQ(failing.live, 0u) << at;
      if (!failing.failed) {
        break;
      }
    }
  }
}

/* A damaged file, from the fuzzer, whose handler refers to an object the table
 * misplaces: reading it sets off a repair, which reads the handler too. */
TEST(Crypt, AHandlerReadDuringItsOwnReadingIsKeptOnce) {
  const string bytes = vector_file("handler-read-twice");
  Failing failing;
  {
    Opened o(bytes, "user pw", false, &failing.allocator);
    ASSERT_EQ(o.result, GPDF_OK);
    EXPECT_TRUE(gpdf_doc_is_repaired(o.doc));
  }
  EXPECT_EQ(failing.live, 0u);
}

/* A cross-reference stream that is an object like any other is left in clear,
 * and so are its strings. */
TEST(Crypt, AStrayCrossReferenceStreamsStringsStayAsTheyAre) {
  Opened o(file({"<</Type /Catalog /Pages 2 0 R /Own 4 0 R>>", PAGES, PAGE,
      stream("/Type /XRef /Said (kept)", "x")}));
  ASSERT_EQ(o.result, GPDF_OK);
  GPDF_EncryptOptions e = passwords("a", "b");
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e;
  options.structure = GPDF_STRUCTURE_TABLE;
  string out;
  ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
  EXPECT_TRUE(holds(out, "(kept)"));
  Opened back(out, "a", true);
  ASSERT_EQ(back.result, GPDF_OK);
  const GPDF_Object * root = nullptr;
  const GPDF_Object * own = nullptr;
  ASSERT_EQ(gpdf_doc_dictionary_get(back.doc, gpdf_doc_trailer(back.doc),
                "Root", &root),
      GPDF_OK);
  ASSERT_EQ(gpdf_doc_dictionary_get(back.doc, root, "Own", &own), GPDF_OK);
  const GPDF_Object * said_ = nullptr;
  ASSERT_EQ(gpdf_doc_dictionary_get(back.doc, own, "Said", &said_), GPDF_OK);
  const uint8_t * data = nullptr;
  size_t length = 0;
  ASSERT_EQ(gpdf_object_string(said_, &data, &length), GPDF_OK);
  EXPECT_EQ(string(reinterpret_cast<const char *>(data), length), "kept");
}

TEST(Crypt, AStreamThatNamesItsCryptFilterIsDeciphered) {
  /* "68656C6C6F" is "hello" in hexadecimal. */
  Opened o(file({"<</Type /Catalog /Pages 2 0 R /One 4 0 R /Two 5 0 R>>",
      PAGES, PAGE,
      stream("/Filter /Crypt /DecodeParms <</Name /StdCF>>", "alone here"),
      stream("/Filter [/Crypt /ASCIIHexDecode] /DecodeParms "
             "[<</Name /StdCF>> null]",
          "68656C6C6F>")}));
  ASSERT_EQ(o.result, GPDF_OK);
  GPDF_EncryptOptions e = passwords("a", "b");
  GPDF_SaveOptions options = {};
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e;
  options.structure = GPDF_STRUCTURE_TABLE;
  string out;
  ASSERT_EQ(save(o.doc, options, out), GPDF_OK);
  EXPECT_FALSE(holds(out, "alone here"));
  EXPECT_FALSE(holds(out, "68656C6C6F>"));

  Opened back(out, "a", true);
  ASSERT_EQ(back.result, GPDF_OK);
  const GPDF_Object * root = nullptr;
  ASSERT_EQ(gpdf_doc_dictionary_get(back.doc, gpdf_doc_trailer(back.doc),
                "Root", &root),
      GPDF_OK);
  const char * const keys[] = {"One", "Two"};
  const char * const expected[] = {"alone here", "hello"};
  for (int i = 0; i < 2; i++) {
    const GPDF_Object * value = nullptr;
    ASSERT_EQ(gpdf_doc_dictionary_get(back.doc, root, keys[i], &value),
        GPDF_OK);
    GPDF_Decoded data = {};
    ASSERT_EQ(gpdf_doc_stream_decode(back.doc, value, &data), GPDF_OK);
    EXPECT_EQ(string(reinterpret_cast<const char *>(data.data), data.length),
        expected[i]);
    gpdf_decoded_clear(&data, nullptr);
  }
  EXPECT_FALSE(back.reported(GPDF_DIAG_DECRYPT));
}

/* Some writers give the key's length in bytes where bits are asked for. */
TEST(Crypt, AKeyLengthGivenInBytesIsUnderstood) {
  string bytes = vector_file("r4-rc4");
  const size_t at = bytes.rfind("/Length 128");
  ASSERT_NE(at, string::npos);
  bytes.replace(at, 11, "/Length 16 ");
  Opened o(bytes, "user pw");
  ASSERT_EQ(o.result, GPDF_OK);
  EXPECT_FALSE(gpdf_doc_is_locked(o.doc));
  GPDF_Encryption e = {};
  ASSERT_EQ(gpdf_doc_encryption(o.doc, &e), GPDF_OK);
  EXPECT_EQ(e.key_bits, 128u);
  EXPECT_EQ(said(o.doc), plain_says());
}

TEST(Crypt, AStreamWhereTheDictionaryHasAValueIsNoHandlerRead) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE,
                    "<</Filter /Standard /V 5 0 R>>", stream("/X [1]", "x")},
      " /Encrypt 4 0 R /ID [(a) (a)]"));
  EXPECT_EQ(l.result, GPDF_OK);
  EXPECT_TRUE(l.reported(GPDF_DIAG_SECURITY_HANDLER));
}

/* The chain of tables cannot be read through, so the file is scanned before
 * its handler is.  The entry of object 5 leads nowhere, so reading the
 * handler's dictionary during that scan sets off another inside it. */
TEST(Crypt, AScanSetOffInsideAScanKeepsNothingTwice) {
  string objects = file({"<</Type /Catalog /Pages 2 0 R>>",
                            "<</Type /Pages /Kids [] /Count 0>>", "null",
                            "<</Filter /Standard /V 5 0 R>>", "4",
                            "<</Type /ObjStm /N 1 /First 4 /Length 5>>\n"
                            "stream\n7 0 1\nendstream"},
      " /Encrypt 4 0 R /ID [(a) (a)] /Prev 3");
  /* The fifth entry after the free one, made to point at the header. */
  const size_t table = objects.find("0000000000 65535 f \n");
  objects.replace(table + 5 * 20, 10, "0000000001");
  Failing counting;
  {
    Loaded l(objects, &counting.allocator);
    EXPECT_EQ(l.result, GPDF_OK);
  }
  EXPECT_EQ(counting.live, 0u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
