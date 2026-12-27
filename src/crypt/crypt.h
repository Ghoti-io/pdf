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
 * The algorithms of the standard security handler, on bytes.
 */

#ifndef GHOTI_IO_GPDF_SRC_CRYPT_CRYPT_H
#define GHOTI_IO_GPDF_SRC_CRYPT_CRYPT_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/crypt.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The longest password of revisions 5 and 6, and the padded one of 2 to 4. */
#define GPDF_PASSWORD_MAX 127u
#define GPDF_PASSWORD_PAD 32u

/* What a key depends on, as the dictionary and the file state it. */
typedef struct gpdf_Secrets {
  unsigned version;
  unsigned revision;
  size_t key_length; /* Bytes. */
  uint32_t p;
  bool encrypt_metadata;
  uint8_t o[48];
  uint8_t u[48];
  uint8_t oe[32];
  uint8_t ue[32];
  uint8_t perms[16];
  const uint8_t * id; /* The first string of /ID. */
  size_t id_length;
} gpdf_Secrets;

/*
 * Whether a password, as its bytes are, opens the document, and the file key if
 * it does.  `owner` says whose it was.  GPDF_ERR_MISMATCH for neither.
 */
GPDF_Result gpdf_crypt_authenticate(const GPDF_Allocator * allocator,
    const gpdf_Secrets * secrets, const uint8_t * password, size_t length,
    uint8_t key[32], bool * owner);

/* Whether `/Perms` says what `/P` and `/EncryptMetadata` do (revision 5 and
 * 6). */
bool gpdf_crypt_perms_agree(const gpdf_Secrets * secrets,
    const uint8_t key[32]);

/*
 * Make the strings of revision 6 for two prepared passwords, with a new file
 * key.  Fills o, u, oe, ue and perms; p and encrypt_metadata are read.
 */
GPDF_Result gpdf_crypt_make(const GPDF_Allocator * allocator,
    gpdf_Secrets * secrets, const uint8_t * user, size_t user_length,
    const uint8_t * owner, size_t owner_length, GPDF_Random random,
    void * context, uint8_t key[32]);

/* The longest that `length` bytes can be once encrypted. */
size_t gpdf_crypt_encrypted_size(GPDF_CryptMethod method, size_t length);

/*
 * Decrypt the data of one string or stream.  `out` has room for `length` bytes.
 * `*sound` is false where the bytes are not what the method makes; what could
 * be decrypted is still given.
 */
GPDF_Result gpdf_crypt_decrypt(GPDF_CryptMethod method, const uint8_t * key,
    size_t key_length, uint32_t number, uint16_t generation,
    const uint8_t * data, size_t length, uint8_t * out, size_t * out_length,
    bool * sound);

/* Encrypt it.  `out` has room for gpdf_crypt_encrypted_size() bytes. */
GPDF_Result gpdf_crypt_encrypt(GPDF_CryptMethod method, const uint8_t * key,
    size_t key_length, uint32_t number, uint16_t generation,
    const uint8_t * data, size_t length, GPDF_Random random, void * context,
    uint8_t * out, size_t * out_length);

#endif // GHOTI_IO_GPDF_SRC_CRYPT_CRYPT_H
