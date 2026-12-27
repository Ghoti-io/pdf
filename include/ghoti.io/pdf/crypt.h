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
 * The standard security handler (ISO 32000-1, 7.6): documents protected by
 * passwords.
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
 */

#ifndef GHOTI_IO_GPDF_CRYPT_H
#define GHOTI_IO_GPDF_CRYPT_H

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
  unsigned revision; ///< `/R`: 2 to 6.
  unsigned key_bits;
  GPDF_CryptMethod streams;
  GPDF_CryptMethod strings;
  GPDF_CryptMethod attachments; ///< Embedded file streams.
  uint32_t permissions;         ///< GPDF_Permission flags.
  bool encrypt_metadata;
  bool unlocked; ///< A password has opened it.
  bool owner;    ///< That password was the owner's.
  /** RC4, or a key made with MD5, or revision 5: methods that no longer hold
   * against a determined attacker. */
  bool weak;
} GPDF_Encryption;

/** Fill `out` with `n` bytes from a generator fit for keys. */
typedef GPDF_Result (*GPDF_Random)(void * context, void * out, size_t n);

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

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_CRYPT_H
