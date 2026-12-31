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
 * The public-key handler against other implementations.
 *
 *     pubsec write <plain.pdf> <directory> <keys>
 *     pubsec read <keys> <expected text> <file>...
 *
 * `write` makes the files `<directory>/gl-*.pdf`, for pubsec_peers.py and
 * PubSecPeer.java to open.  `read` opens files those made, as `alice` (as
 * `carol` one whose name has `ecdh`), and says whether the first page holds the
 * text.  `<keys>` is tests/data/pubsec.
 */

#include <ghoti.io/pdf/pdf.h>

#include <ghoti.io/certificate/key.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_MAX (1u << 20)

typedef struct Bytes {
  unsigned char bytes[FILE_MAX];
  size_t length;
} Bytes;

static Bytes * slurp(const char * directory, const char * name) {
  char path[4096];
  Bytes * b = calloc(1, sizeof *b);
  FILE * in;

  snprintf(path, sizeof path, "%s%s%s", directory, *directory ? "/" : "", name);
  in = b ? fopen(path, "rb") : NULL;
  if (!in) {
    fprintf(stderr, "pubsec: cannot read %s\n", path);
    exit(2);
  }
  b->length = fread(b->bytes, 1, sizeof b->bytes, in);
  fclose(in);
  return b;
}

static GPDF_Result to_file(void * context, const void * bytes, size_t length) {
  return fwrite(bytes, 1, length, context) == length ? GPDF_OK : GPDF_ERR_IO;
}

static int write_one(const Bytes * plain, const char * directory,
    const char * name, const GPDF_EncryptOptions * encrypt) {
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_SaveOptions options = {0};
  GPDF_Result result;
  char path[4096];
  FILE * out = NULL;

  options.mode = GPDF_SAVE_REWRITE;
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = encrypt;
  snprintf(path, sizeof path, "%s/gl-%s.pdf", directory, name);
  result = gpdf_source_create_memory(NULL, plain->bytes, plain->length, &source);
  if (result == GPDF_OK) {
    result = gpdf_doc_load(NULL, source, NULL, &doc);
  }
  if (result == GPDF_OK) {
    out = fopen(path, "wb");
    result = out ? gpdf_doc_save(doc, &options, to_file, out) : GPDF_ERR_IO;
  }
  if (out && fclose(out) && result == GPDF_OK) {
    result = GPDF_ERR_IO;
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  printf("gl-%s: %s\n", name, gpdf_result_string(result));
  return result != GPDF_OK;
}

static int write_all(char ** argv) {
  Bytes * plain = slurp("", argv[2]);
  const char * directory = argv[3];
  Bytes * alice = slurp(argv[4], "alice.cert.der");
  Bytes * bob = slurp(argv[4], "bob.cert.der");
  Bytes * carol = slurp(argv[4], "carol.cert.der");
  GPDF_Recipient two[2] = {
      {alice->bytes, alice->length, GPDF_PERMIT_ALL, true},
      {bob->bytes, bob->length, GPDF_PERMIT_COPY, false}};
  GPDF_Recipient same[2] = {
      {alice->bytes, alice->length, GPDF_PERMIT_PRINT, false},
      {bob->bytes, bob->length, GPDF_PERMIT_PRINT, false}};
  GPDF_Recipient curve = {carol->bytes, carol->length, GPDF_PERMIT_ALL, false};
  GPDF_EncryptOptions e = {0};
  int failed = 0;

  e.recipients = two;
  e.recipient_count = 2;
  failed |= write_one(plain, directory, "two", &e);
  e.leave_metadata = true;
  failed |= write_one(plain, directory, "clear-metadata", &e);
  e.leave_metadata = false;
  e.oaep = true;
  failed |= write_one(plain, directory, "oaep", &e);
  e.oaep = false;
  e.recipients = same;
  failed |= write_one(plain, directory, "one-message", &e);
  e.recipients = &curve;
  e.recipient_count = 1;
  failed |= write_one(plain, directory, "ec", &e);
  free(plain);
  free(alice);
  free(bob);
  free(carol);
  return failed;
}

static int read_one(const char * keys, const char * want, const char * path) {
  int curve = strstr(path, "ecdh") != NULL;
  Bytes * certificate =
      slurp(keys, curve ? "carol.cert.der" : "alice.cert.der");
  Bytes * pem = slurp(keys, curve ? "carol.key.pem" : "alice.key.pem");
  Bytes * file = slurp("", path);
  GCERT_Key * key = NULL;
  GPDF_Source * source = NULL;
  GPDF_Doc * doc = NULL;
  GPDF_Credential credential = {0};
  GPDF_LoadOptions options = {0};
  GPDF_Encryption how = {0};
  GPDF_Page page = {0};
  GPDF_Decoded data = {0};
  const GPDF_Object * object = NULL;
  const GPDF_Object * contents = NULL;
  int found = 0;
  GPDF_Result result = GPDF_ERR_INTERNAL;

  if (gcert_key_from_pem(NULL, pem->bytes, pem->length, NULL, 0, NULL, &key) ==
      GCERT_OK) {
    result = gpdf_source_create_memory(
        NULL, file->bytes, file->length, &source);
  }
  credential.certificate = certificate->bytes;
  credential.certificate_length = certificate->length;
  credential.key = key;
  options.credential = &credential;
  if (result == GPDF_OK) {
    result = gpdf_doc_load(NULL, source, &options, &doc);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_encryption(doc, &how);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_page(doc, 0, &page);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_resolve(doc, page.ref, &object);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_dictionary_get(doc, object, "Contents", &contents);
  }
  if (result == GPDF_OK && gpdf_array_get(contents, 0)) {
    result = gpdf_doc_get(doc, gpdf_array_get(contents, 0), &contents);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_stream_decode(doc, contents, &data);
  }
  if (result == GPDF_OK) {
    size_t n = strlen(want);
    for (size_t i = 0; !found && i + n <= data.length; i++) {
      found = !memcmp(data.data + i, want, n);
    }
  }
  printf("%s: %s, V %u, %u bits, permissions %x%s%s, text %s\n",
      strrchr(path, '/') ? strrchr(path, '/') + 1 : path,
      gpdf_result_string(result), how.version, how.key_bits,
      (unsigned)how.permissions, how.owner ? ", owner" : "",
      how.weak ? ", weak" : "", found ? "found" : "MISSING");
  gpdf_decoded_clear(&data, NULL);
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
  gcert_key_free(key);
  free(certificate);
  free(pem);
  free(file);
  return !found;
}

int main(int argc, char ** argv) {
  int failed = 0;
  if (argc == 5 && !strcmp(argv[1], "write")) {
    return write_all(argv);
  }
  if (argc >= 5 && !strcmp(argv[1], "read")) {
    for (int i = 4; i < argc; i++) {
      failed |= read_one(argv[2], argv[3], argv[i]);
    }
    return failed;
  }
  fprintf(stderr, "usage: pubsec write|read ...\n");
  return 2;
}
