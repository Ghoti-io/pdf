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
 * The standard security handler's algorithms: ISO 32000-1, 7.6.3 for revisions
 * 2 to 4.  Revision 5 is Adobe's extension level 3 to that standard, and
 * revision 6 the hardened hash of ISO 32000-2, whose text this was not written
 * from: the procedure is the one publicly described, and what it gives is
 * checked against files other implementations wrote and read.
 */

#include "crypt.h"

#include <ghoti.io/security/aes.h>
#include <ghoti.io/security/aes_cbc.h>
#include <ghoti.io/security/md5.h>
#include <ghoti.io/security/rc4.h>
#include <ghoti.io/security/secret.h>
#include <ghoti.io/security/sha256.h>
#include <ghoti.io/security/sha384.h>
#include <ghoti.io/security/sha512.h>

#include <string.h>

/* Algorithm 2's padding string. */
static const uint8_t PAD[GPDF_PASSWORD_PAD] = {0x28, 0xBF, 0x4E, 0x5E, 0x4E,
    0x75, 0x8A, 0x41, 0x64, 0x00, 0x4E, 0x56, 0xFF, 0xFA, 0x01, 0x08, 0x2E,
    0x2E, 0x00, 0xB6, 0xD0, 0x68, 0x3E, 0x80, 0x2F, 0x0C, 0xA9, 0xFE, 0x64,
    0x53, 0x69, 0x7A};

static const uint8_t ZERO_IV[GSEC_AES_BLOCK_LEN];

static GPDF_Result crypto(GSEC_Result result) {
  return result == GSEC_OK ? GPDF_OK : GPDF_ERR_INTERNAL;
}

static void pad_password(const uint8_t * password, size_t length,
    uint8_t out[GPDF_PASSWORD_PAD]) {
  size_t own = length < GPDF_PASSWORD_PAD ? length : GPDF_PASSWORD_PAD;
  if (own) {
    memcpy(out, password, own);
  }
  memcpy(out + own, PAD, GPDF_PASSWORD_PAD - own);
}

static void little_endian(uint32_t value, uint8_t out[4]) {
  int i;
  for (i = 0; i < 4; i++) {
    out[i] = (uint8_t)(value >> (8 * i));
  }
}

/* Algorithm 2: the file key from a padded user password. */
static GPDF_Result file_key(const gpdf_Secrets * s,
    const uint8_t padded[GPDF_PASSWORD_PAD], uint8_t key[32]) {
  static const uint8_t ALL[4] = {0xFF, 0xFF, 0xFF, 0xFF};
  GSEC_Md5 md5;
  uint8_t digest[GSEC_MD5_DIGEST_LEN];
  uint8_t p[4];
  int i;
  GSEC_Result result = gsec_md5_init(&md5);

  little_endian(s->p, p);
  if (result == GSEC_OK) {
    result = gsec_md5_update(&md5, padded, GPDF_PASSWORD_PAD);
  }
  if (result == GSEC_OK) {
    result = gsec_md5_update(&md5, s->o, 32);
  }
  if (result == GSEC_OK) {
    result = gsec_md5_update(&md5, p, sizeof p);
  }
  if (result == GSEC_OK && s->id_length) {
    result = gsec_md5_update(&md5, s->id, s->id_length);
  }
  if (result == GSEC_OK && s->revision >= 4 && !s->encrypt_metadata) {
    result = gsec_md5_update(&md5, ALL, sizeof ALL);
  }
  if (result == GSEC_OK) {
    result = gsec_md5_final(&md5, digest);
  }
  for (i = 0; result == GSEC_OK && s->revision >= 3 && i < 50; i++) {
    result = gsec_md5(digest, s->key_length, digest);
  }
  memcpy(key, digest, s->key_length);
  gsec_wipe(digest, sizeof digest);
  return crypto(result);
}

/* RC4 with each byte of the key combined with `round`, in place. */
static GSEC_Result rc4_round(const uint8_t * key, size_t length,
    unsigned round, uint8_t * data, size_t data_length) {
  uint8_t turned[32];
  size_t i;
  GSEC_Result result;
  for (i = 0; i < length; i++) {
    turned[i] = (uint8_t)(key[i] ^ round);
  }
  result = gsec_rc4(turned, length, data, data_length, data);
  gsec_wipe(turned, sizeof turned);
  return result;
}

/* Algorithms 4 to 6: whether a padded password is the user's. */
static GPDF_Result user_2_to_4(const gpdf_Secrets * s,
    const uint8_t padded[GPDF_PASSWORD_PAD], uint8_t key[32]) {
  uint8_t made[GPDF_PASSWORD_PAD];
  size_t compared = sizeof made;
  GSEC_Result result = GSEC_OK;
  GPDF_Result status = file_key(s, padded, key);
  unsigned i;

  if (status != GPDF_OK) {
    return status;
  }
  if (s->revision == 2) {
    result = gsec_rc4(key, s->key_length, PAD, sizeof PAD, made);
  } else {
    GSEC_Md5 md5;
    result = gsec_md5_init(&md5);
    if (result == GSEC_OK) {
      result = gsec_md5_update(&md5, PAD, sizeof PAD);
    }
    if (result == GSEC_OK && s->id_length) {
      result = gsec_md5_update(&md5, s->id, s->id_length);
    }
    if (result == GSEC_OK) {
      result = gsec_md5_final(&md5, made);
    }
    compared = GSEC_MD5_DIGEST_LEN;
    for (i = 0; result == GSEC_OK && i < 20; i++) {
      result = rc4_round(key, s->key_length, i, made, compared);
    }
  }
  if (result != GSEC_OK) {
    return GPDF_ERR_INTERNAL;
  }
  return gsec_equal(made, s->u, compared) == GSEC_OK ? GPDF_OK
                                                     : GPDF_ERR_MISMATCH;
}

/* Algorithm 7: the user password that an owner password unlocks from `/O`. */
static GPDF_Result owner_2_to_4(const gpdf_Secrets * s,
    const uint8_t * password, size_t length, uint8_t key[32]) {
  uint8_t padded[GPDF_PASSWORD_PAD];
  uint8_t digest[GSEC_MD5_DIGEST_LEN];
  uint8_t user[GPDF_PASSWORD_PAD];
  GSEC_Result result;
  GPDF_Result status = GPDF_ERR_INTERNAL;
  int i;

  pad_password(password, length, padded);
  result = gsec_md5(padded, sizeof padded, digest);
  for (i = 0; result == GSEC_OK && s->revision >= 3 && i < 50; i++) {
    result = gsec_md5(digest, s->key_length, digest);
  }
  memcpy(user, s->o, sizeof user);
  if (result == GSEC_OK) {
    if (s->revision == 2) {
      result = gsec_rc4(digest, s->key_length, user, sizeof user, user);
    } else {
      for (i = 19; result == GSEC_OK && i >= 0; i--) {
        result = rc4_round(
            digest, s->key_length, (unsigned)i, user, sizeof user);
      }
    }
  }
  if (result == GSEC_OK) {
    status = user_2_to_4(s, user, key);
  }
  gsec_wipe(padded, sizeof padded);
  gsec_wipe(digest, sizeof digest);
  gsec_wipe(user, sizeof user);
  return status;
}

/*
 * The hash of revisions 5 and 6 of a password, a salt of 8 bytes and, for the
 * owner's, the 48 bytes of `/U`.
 */
static GPDF_Result hash_5_6(const GPDF_Allocator * a, unsigned revision,
    const uint8_t * password, size_t length, const uint8_t * salt,
    const uint8_t * u, uint8_t out[32]) {
  enum { BLOCKS = 64 };
  size_t u_length = u ? 48 : 0;
  size_t longest = (size_t)BLOCKS * (GPDF_PASSWORD_MAX + 64 + 48);
  uint8_t k[64];
  size_t k_length = GSEC_SHA256_DIGEST_LEN;
  uint8_t * plain;
  uint8_t * e;
  GSEC_Sha256 sha;
  GSEC_Result result = gsec_sha256_init(&sha);
  unsigned round = 0;

  if (result == GSEC_OK && length) {
    result = gsec_sha256_update(&sha, password, length);
  }
  if (result == GSEC_OK) {
    result = gsec_sha256_update(&sha, salt, 8);
  }
  if (result == GSEC_OK && u_length) {
    result = gsec_sha256_update(&sha, u, u_length);
  }
  if (result == GSEC_OK) {
    result = gsec_sha256_final(&sha, k);
  }
  if (result != GSEC_OK || revision < 6) {
    if (result == GSEC_OK) {
      memcpy(out, k, 32);
    }
    gsec_wipe(k, sizeof k);
    return crypto(result);
  }
  plain = a->malloc_fn(a->ctx, longest);
  e = a->malloc_fn(a->ctx, longest);
  if (!plain || !e) {
    a->free_fn(a->ctx, plain);
    a->free_fn(a->ctx, e);
    gsec_wipe(k, sizeof k);
    return GPDF_ERR_OOM;
  }
  for (;;) {
    size_t one = length + k_length + u_length;
    size_t all = one * BLOCKS;
    unsigned sum = 0;
    size_t i;

    if (length) {
      memcpy(plain, password, length);
    }
    memcpy(plain + length, k, k_length);
    if (u_length) {
      memcpy(plain + length + k_length, u, u_length);
    }
    for (i = 1; i < BLOCKS; i++) {
      memcpy(plain + i * one, plain, one);
    }
    result = gsec_aes_cbc_encrypt(k, 16, k + 16, plain, all, e);
    if (result != GSEC_OK) {
      break;
    }
    for (i = 0; i < 16; i++) {
      sum += e[i];
    }
    if (sum % 3 == 0) {
      k_length = GSEC_SHA256_DIGEST_LEN;
      result = gsec_sha256(e, all, k);
    } else if (sum % 3 == 1) {
      k_length = GSEC_SHA384_DIGEST_LEN;
      result = gsec_sha384(e, all, k);
    } else {
      k_length = GSEC_SHA512_DIGEST_LEN;
      result = gsec_sha512(e, all, k);
    }
    round++;
    if (result != GSEC_OK ||
        (round >= 64 && (unsigned)e[all - 1] <= round - 32)) {
      break;
    }
  }
  if (result == GSEC_OK) {
    memcpy(out, k, 32);
  }
  gsec_wipe(plain, longest);
  gsec_wipe(e, longest);
  gsec_wipe(k, sizeof k);
  a->free_fn(a->ctx, plain);
  a->free_fn(a->ctx, e);
  return crypto(result);
}

static GPDF_Result authenticate_5_6(const GPDF_Allocator * a,
    const gpdf_Secrets * s, const uint8_t * password, size_t length,
    uint8_t key[32], bool * owner) {
  uint8_t hash[32];
  int whose;

  if (length > GPDF_PASSWORD_MAX) {
    length = GPDF_PASSWORD_MAX;
  }
  /* The owner's first: a password that is both is the owner's. */
  for (whose = 1; whose >= 0; whose--) {
    const uint8_t * stored = whose ? s->o : s->u;
    const uint8_t * u = whose ? s->u : NULL;
    GPDF_Result result = hash_5_6(
        a, s->revision, password, length, stored + 32, u, hash);
    if (result != GPDF_OK) {
      return result;
    }
    if (gsec_equal(hash, stored, 32) != GSEC_OK) {
      continue;
    }
    result = hash_5_6(
        a, s->revision, password, length, stored + 40, u, hash);
    if (result == GPDF_OK) {
      result = crypto(gsec_aes_cbc_decrypt(
          hash, 32, ZERO_IV, whose ? s->oe : s->ue, 32, key));
    }
    gsec_wipe(hash, sizeof hash);
    *owner = whose != 0;
    return result;
  }
  gsec_wipe(hash, sizeof hash);
  return GPDF_ERR_MISMATCH;
}

GPDF_Result gpdf_crypt_authenticate(const GPDF_Allocator * allocator,
    const gpdf_Secrets * secrets, const uint8_t * password, size_t length,
    uint8_t key[32], bool * owner) {
  uint8_t padded[GPDF_PASSWORD_PAD];
  GPDF_Result result;

  if (secrets->revision >= 5) {
    return authenticate_5_6(
        allocator, secrets, password, length, key, owner);
  }
  result = owner_2_to_4(secrets, password, length, key);
  if (result == GPDF_OK) {
    *owner = true;
  } else if (result == GPDF_ERR_MISMATCH) {
    pad_password(password, length, padded);
    result = user_2_to_4(secrets, padded, key);
    *owner = false;
    gsec_wipe(padded, sizeof padded);
  }
  if (result != GPDF_OK) {
    gsec_wipe(key, 32);
  }
  return result;
}

bool gpdf_crypt_perms_agree(
    const gpdf_Secrets * secrets, const uint8_t key[32]) {
  uint8_t plain[16];
  uint8_t p[4];
  if (gsec_aes_decrypt(key, 32, secrets->perms, plain) != GSEC_OK) {
    return false;
  }
  little_endian(secrets->p, p);
  return !memcmp(plain + 9, "adb", 3) && !memcmp(plain, p, 4) &&
      plain[8] == (secrets->encrypt_metadata ? 'T' : 'F');
}

GPDF_Result gpdf_crypt_make(const GPDF_Allocator * allocator,
    gpdf_Secrets * s, const uint8_t * user, size_t user_length,
    const uint8_t * owner, size_t owner_length, GPDF_Random random,
    void * context, uint8_t key[32]) {
  uint8_t drawn[32 + 4 * 8 + 4];
  uint8_t hash[32];
  uint8_t plain[16];
  int whose;
  GPDF_Result result = random(context, drawn, sizeof drawn);

  if (result != GPDF_OK) {
    return result;
  }
  memcpy(key, drawn, 32);
  if (user_length > GPDF_PASSWORD_MAX) {
    user_length = GPDF_PASSWORD_MAX;
  }
  if (owner_length > GPDF_PASSWORD_MAX) {
    owner_length = GPDF_PASSWORD_MAX;
  }
  /* The user's first: the owner's hash is over `/U`. */
  for (whose = 0; result == GPDF_OK && whose < 2; whose++) {
    const uint8_t * password = whose ? owner : user;
    size_t length = whose ? owner_length : user_length;
    uint8_t * stored = whose ? s->o : s->u;
    const uint8_t * u = whose ? s->u : NULL;
    memcpy(stored + 32, drawn + 32 + 16 * whose, 16);
    result = hash_5_6(
        allocator, 6, password, length, stored + 32, u, stored);
    if (result == GPDF_OK) {
      result = hash_5_6(
          allocator, 6, password, length, stored + 40, u, hash);
    }
    if (result == GPDF_OK) {
      result = crypto(gsec_aes_cbc_encrypt(
          hash, 32, ZERO_IV, key, 32, whose ? s->oe : s->ue));
    }
  }
  if (result == GPDF_OK) {
    little_endian(s->p, plain);
    memset(plain + 4, 0xFF, 4);
    plain[8] = s->encrypt_metadata ? 'T' : 'F';
    memcpy(plain + 9, "adb", 3);
    memcpy(plain + 12, drawn + 64, 4);
    result = crypto(gsec_aes_encrypt(key, 32, plain, s->perms));
  }
  gsec_wipe(drawn, sizeof drawn);
  gsec_wipe(hash, sizeof hash);
  return result;
}

/* Algorithm 1: the key of one object, for the methods that have one. */
static GPDF_Result object_key(GPDF_CryptMethod method, const uint8_t * key,
    size_t key_length, uint32_t number, uint16_t generation, uint8_t out[32],
    size_t * out_length) {
  uint8_t input[32 + 5 + 4];
  size_t length = key_length;
  GSEC_Result result;

  if (method == GPDF_CRYPT_AES_256) {
    memcpy(out, key, 32);
    *out_length = 32;
    return GPDF_OK;
  }
  memcpy(input, key, key_length);
  input[length++] = (uint8_t)number;
  input[length++] = (uint8_t)(number >> 8);
  input[length++] = (uint8_t)(number >> 16);
  input[length++] = (uint8_t)generation;
  input[length++] = (uint8_t)(generation >> 8);
  if (method == GPDF_CRYPT_AES_128) {
    memcpy(input + length, "sAlT", 4);
    length += 4;
  }
  result = gsec_md5(input, length, out);
  *out_length = key_length + 5 < 16 ? key_length + 5 : 16;
  gsec_wipe(input, sizeof input);
  return crypto(result);
}

size_t gpdf_crypt_encrypted_size(GPDF_CryptMethod method, size_t length) {
  if (method != GPDF_CRYPT_AES_128 && method != GPDF_CRYPT_AES_256) {
    return length;
  }
  /* The initialization vector, and the data padded to whole blocks. */
  return length > SIZE_MAX - 32 ? SIZE_MAX : 16 + (length / 16 + 1) * 16;
}

GPDF_Result gpdf_crypt_decrypt(GPDF_CryptMethod method, const uint8_t * key,
    size_t key_length, uint32_t number, uint16_t generation,
    const uint8_t * data, size_t length, uint8_t * out, size_t * out_length,
    bool * sound) {
  uint8_t own[32];
  size_t own_length = 0;
  size_t whole;
  GPDF_Result result;

  *sound = true;
  *out_length = 0;
  if (method == GPDF_CRYPT_NONE) {
    if (length) {
      memcpy(out, data, length);
    }
    *out_length = length;
    return GPDF_OK;
  }
  if (!length) {
    return GPDF_OK; /* Nothing was hidden. */
  }
  result = object_key(method, key, key_length, number, generation, own,
      &own_length);
  if (result != GPDF_OK) {
    return result;
  }
  if (method == GPDF_CRYPT_RC4) {
    result = crypto(gsec_rc4(own, own_length, data, length, out));
    *out_length = length;
  } else if (length < 32) {
    *sound = length == 16; /* A vector with nothing after it. */
  } else {
    whole = (length - 16) / 16 * 16;
    result = crypto(gsec_aes_cbc_decrypt(
        own, own_length, data, data + 16, whole, out));
    if (result == GPDF_OK) {
      uint8_t padding = out[whole - 1];
      size_t i;
      bool good = padding >= 1 && padding <= 16;
      for (i = 0; good && i < padding; i++) {
        good = out[whole - 1 - i] == padding;
      }
      *out_length = good ? whole - padding : whole;
      *sound = good && whole == length - 16;
    }
  }
  gsec_wipe(own, sizeof own);
  return result;
}

GPDF_Result gpdf_crypt_encrypt(GPDF_CryptMethod method, const uint8_t * key,
    size_t key_length, uint32_t number, uint16_t generation,
    const uint8_t * data, size_t length, GPDF_Random random, void * context,
    uint8_t * out, size_t * out_length) {
  uint8_t own[32];
  size_t own_length = 0;
  GPDF_Result result;

  *out_length = 0;
  if (method == GPDF_CRYPT_NONE) {
    if (length) {
      memcpy(out, data, length);
    }
    *out_length = length;
    return GPDF_OK;
  }
  result = object_key(method, key, key_length, number, generation, own,
      &own_length);
  if (result == GPDF_OK && method == GPDF_CRYPT_RC4) {
    if (length) {
      result = crypto(gsec_rc4(own, own_length, data, length, out));
    }
    *out_length = length;
  } else if (result == GPDF_OK) {
    size_t whole = length / 16 * 16;
    uint8_t last[16];
    size_t rest = length - whole;
    result = random(context, out, 16);
    if (rest) {
      memcpy(last, data + whole, rest);
    }
    memset(last + rest, (int)(16 - rest), 16 - rest);
    if (result == GPDF_OK && whole) {
      result = crypto(gsec_aes_cbc_encrypt(
          own, own_length, out, data, whole, out + 16));
    }
    /* The last block is chained to the one before it, or to the vector. */
    if (result == GPDF_OK) {
      result = crypto(gsec_aes_cbc_encrypt(
          own, own_length, out + whole, last, 16, out + 16 + whole));
    }
    *out_length = 16 + whole + 16;
    gsec_wipe(last, sizeof last);
  }
  gsec_wipe(own, sizeof own);
  return result;
}
