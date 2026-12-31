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
 * @file crypt.h
 *
 * Encrypted documents (ISO 32000-1, 7.6): the standard security handler, which
 * protects a document with passwords, and the public-key security handler,
 * which encrypts it to the holders of certificates (below, after the
 * passwords).
 *
 * A document is opened with the password of GPDF_LoadOptions, or the empty one,
 * which is what a document that only restricts permissions has as its user
 * password.  A document no password has opened yet is **locked**: it loads, and
 * its cross-reference sections and the objects outside object streams can be
 * read, their strings and stream data still encrypted.  Everything that needs
 * what is inside is ::GPDF_ERR_MISMATCH until gpdf_doc_authenticate() takes a
 * password.  An unlocked document reads like any other: its strings and stream
 * data are plain.
 *
 * **What encryption here gives is secrecy, and not integrity.**  AES-CBC and
 * RC4 detect no change to what they hide.
 *
 * **Permissions are reported and not enforced.**  They are a request of the
 * author's, which the holder of a password that opens the file can ignore.
 *
 * Read: every revision, 2 to 6, with RC4 of 40 to 128 bits, AES-128 and
 * AES-256.  Written: revision 6 (AES-256) only, as ISO 32000-2 describes it;
 * a document's older method is continued only on GPDF_SaveOptions'
 * `keep_weak_encryption`.
 *
 * ## Public-key encryption
 *
 * A document whose `/Filter` is `/Adobe.PubSec` (ISO 32000-1, 7.6.4) is
 * encrypted with a key made from a random seed, and the seed is in CMS
 * (PKCS #7) enveloped messages only its recipients can open.  It is opened with
 * a ::GPDF_Credential, the recipient's certificate and private key, in
 * GPDF_LoadOptions or gpdf_doc_authenticate_credential(); without one it is
 * locked, as above, and passwords open nothing.
 *
 * Read: `/SubFilter` `adbe.pkcs7.s3`, `s4` and `s5`, with RC4, AES-128 and
 * AES-256.  Written: `s5` with AES-256 only, the recipients' messages in
 * EnvelopedData with AES-256 in CBC.
 *
 * **A credential that does not open a document says one thing**,
 * ::GPDF_ERR_MISMATCH, whether it is no recipient's, the key is wrong or the
 * message has been altered, and no diagnostic tells them apart.  That is all
 * that can be done: EnvelopedData and the document's own encryption are CBC or
 * a stream cipher with nothing to authenticate them.  Whether an altered file
 * opens, or decrypts cleanly, is itself information about its content.  **A
 * program that opens files others send it must not let the sender see the
 * outcome**, the diagnostics, or how long it took.  The content ciphers RC4,
 * RC2, DES and Triple DES are read, and mark the document weak.
 *
 * The certificates are not validated, on reading or writing: whether one is to
 * be trusted is the caller's to decide.
 */

#ifndef GHOTI_IO_GPDF_CRYPT_H
#define GHOTI_IO_GPDF_CRYPT_H

#include <ghoti.io/certificate/key.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** How one kind of data is encrypted. */
typedef enum {
  GPDF_CRYPT_NONE = 0, ///< Left as it is.
  GPDF_CRYPT_RC4,
  GPDF_CRYPT_AES_128, ///< AES-128 in CBC.
  GPDF_CRYPT_AES_256, ///< AES-256 in CBC.
  GPDF_CRYPT_METHOD_COUNT ///< Number of values; not itself one.
} GPDF_CryptMethod;

/** What the author of an encrypted document allows one opening it as user. */
typedef enum {
  GPDF_PERMIT_PRINT = 1 << 2,
  GPDF_PERMIT_MODIFY = 1 << 3,
  GPDF_PERMIT_COPY = 1 << 4,
  GPDF_PERMIT_ANNOTATE = 1 << 5,
  GPDF_PERMIT_FILL = 1 << 8, ///< Fill in form fields.
  GPDF_PERMIT_ACCESSIBILITY = 1 << 9,
  GPDF_PERMIT_ASSEMBLE = 1 << 10, ///< Insert, delete and rotate pages.
  GPDF_PERMIT_PRINT_HIGH = 1 << 11,
  GPDF_PERMIT_ALL = 0x0F3C
} GPDF_Permission;

/** How a document is encrypted. */
typedef struct GPDF_Encryption {
  unsigned version;  ///< `/V`: 1, 2, 4 or 5.
  unsigned revision; ///< `/R`: 2 to 6; 0 for public-key encryption.
  bool public_key;   ///< Encrypted to certificates, not with passwords.
  unsigned key_bits;
  GPDF_CryptMethod streams;
  GPDF_CryptMethod strings;
  GPDF_CryptMethod attachments; ///< Embedded file streams.
  /** GPDF_Permission flags.  Of public-key encryption they are those of the
   * recipient whose credential opened it, and 0 while locked. */
  uint32_t permissions;
  bool encrypt_metadata;
  bool unlocked; ///< A password or credential has opened it.
  /** That password was the owner's, or the recipient may change the
   * encryption. */
  bool owner;
  /** RC4, or a key made with MD5 or SHA-1, or revision 5: methods that no
   * longer hold against a determined attacker.  Of public-key encryption, also
   * a recipient's message encrypted with RC4, RC2, DES or Triple DES, which is
   * known once a credential has opened it. */
  bool weak;
} GPDF_Encryption;

/** Fill `out` with `n` bytes from a generator fit for keys. */
typedef GPDF_Result (*GPDF_Random)(void * context, void * out, size_t n);

/** What a recipient of a public-key encrypted document opens it with.  Zero
 * it, then give the certificate and one of `key` and `private_key`. */
typedef struct GPDF_Credential {
  const void * certificate; ///< The recipient's, in DER.  Required.
  size_t certificate_length;
  /** An RSA key, or a P-256, P-384 or P-521 key. */
  const GCERT_Key * key;
  /** An X25519 or ML-KEM private key, unencrypted PKCS #8 in DER. */
  const void * private_key;
  size_t private_key_length;
} GPDF_Credential;

/** One certificate to encrypt a document to. */
typedef struct GPDF_Recipient {
  const void * certificate; ///< In DER.  Not validated.
  size_t certificate_length;
  uint32_t permissions; ///< GPDF_Permission flags.
  /** May change the encryption, and do everything. */
  bool owner;
} GPDF_Recipient;

/** What to protect a document with.  All zero is: empty passwords, nothing
 * permitted, everything encrypted. */
typedef struct GPDF_EncryptOptions {
  /** Opens the document with its permissions; NULL or empty for none. UTF-8. */
  const char * user_password;
  size_t user_password_length;
  /** Opens it as its owner; NULL or empty for the user password. UTF-8. */
  const char * owner_password;
  size_t owner_password_length;
  uint32_t permissions; ///< GPDF_Permission flags.
  bool leave_metadata;  ///< Leave XMP metadata streams readable.
  /** Encrypt embedded files only: the document opens without a password, and
   * its attachments do not. */
  bool attachments_only;
  /** Encrypt to these certificates, by the public-key handler, in place of
   * passwords: with `recipient_count` over 0 the passwords are empty and
   * `permissions` is 0, each recipient having its own.  A certificate is named
   * once.  Recipients of the same permissions share one CMS message, and there
   * may be 64 different ones.  RSA recipients are sent the key with PKCS #1
   * v1.5, which every reader takes, unless `oaep` is set, and an
   * elliptic-curve, X25519 or ML-KEM certificate by its own kind of key
   * agreement or encapsulation (certificate's envelope.h).  A certificate
   * with an RSA key too short to be encrypted to is refused. */
  const GPDF_Recipient * recipients;
  size_t recipient_count;
  bool oaep; ///< RSA-OAEP with SHA-256, which some readers do not take.
} GPDF_EncryptOptions;

struct GPDF_Doc;

/**
 * How a document is encrypted.
 *
 * @return ::GPDF_OK; ::GPDF_ERR_INVALID for a NULL argument or a document that
 *   is not encrypted; ::GPDF_ERR_UNSUPPORTED for a security handler other than
 *   the standard one, or one whose dictionary cannot be understood.
 */
GPDF_API GPDF_Result gpdf_doc_encryption(
    const struct GPDF_Doc * doc, GPDF_Encryption * out);

/** Whether the document is encrypted and no password has opened it. */
GPDF_API bool gpdf_doc_is_locked(const struct GPDF_Doc * doc);

/**
 * Open a document with a password, the user's or the owner's.
 *
 * Every object the document has given before is gone, as after
 * gpdf_doc_trim().  A document already open may be given its owner password.
 * One with changes may not be given any.
 *
 * @param doc The document.
 * @param password UTF-8; may be NULL when `length` is 0.
 * @param length Its length in bytes.
 * @return ::GPDF_OK; ::GPDF_ERR_MISMATCH for a password that opens nothing,
 *   which changes nothing; ::GPDF_ERR_UNSUPPORTED as
 *   gpdf_doc_encryption(); ::GPDF_ERR_INVALID; or what reading the document
 *   then returns.
 */
GPDF_API GPDF_Result gpdf_doc_authenticate(
    struct GPDF_Doc * doc, const char * password, size_t length);

/**
 * Open a public-key encrypted document as one of its recipients.
 *
 * Every object the document has given before is gone, as after
 * gpdf_doc_trim().  One with changes may not be given any.
 *
 * @param doc The document.
 * @param credential The recipient's certificate and private key.
 * @return ::GPDF_OK; ::GPDF_ERR_MISMATCH for a credential that opens nothing,
 *   whatever the reason, which changes nothing, and for a document encrypted
 *   with passwords; ::GPDF_ERR_UNSUPPORTED for a handler or a CMS algorithm
 *   not done; ::GPDF_ERR_INVALID; or what reading the document then returns.
 */
GPDF_API GPDF_Result gpdf_doc_authenticate_credential(
    struct GPDF_Doc * doc, const GPDF_Credential * credential);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_CRYPT_H
