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
 */

/**
 * @file
 *
 * The standard security handler on a document's objects.
 */

#ifndef GHOTI_IO_GPDF_SRC_CRYPT_SECURE_H
#define GHOTI_IO_GPDF_SRC_CRYPT_SECURE_H

#include "crypt.h"

#include <ghoti.io/pdf/macros.h>

#include <ghoti.io/pdf/doc.h>
#include <ghoti.io/pdf/object.h>

/* How one document, being read or written, is encrypted. */
typedef struct gpdf_Security {
  GPDF_Result usable; /* GPDF_ERR_UNSUPPORTED for what is not understood. */
  gpdf_Secrets secrets;
  GPDF_CryptMethod streams;
  GPDF_CryptMethod strings;
  GPDF_CryptMethod attachments;
  /* The dictionary, its references followed; NULL when not usable. */
  const GPDF_Object * dictionary;
  uint32_t number; /* Its object's, or 0 where the trailer holds it. */
  uint8_t key[32];
  bool unlocked;
  bool owner;
  /* The public-key handler: its `/Recipients`, in `dictionary`, a string or
   * an array of them.  `secrets.p` is what the message that opened it says. */
  bool public_key;
  const GPDF_Object * recipients;
  bool weak_message; /* That message's cipher is a weak one. */
  uint8_t * id; /* What `secrets.id` points at. */
} gpdf_Security;

/* The generator used where the caller gives none. */
GPDF_Result gpdf_security_random(void * context, void * out, size_t n);

/* Wipe and free.  NULL is allowed. */
void gpdf_security_free(
    const GPDF_Allocator * allocator, gpdf_Security * security);

/* Whether reading what is inside needs a password not yet given. */
bool gpdf_security_locked(const gpdf_Security * security);

/*
 * Read the encryption dictionary of a document, `value` being what the trailer
 * says it is and `id` the trailer's `/ID`, either a reference or not.  What
 * cannot be understood gives a handler that is not usable.
 */
GPDF_Result gpdf_security_read(GPDF_Doc * doc, const GPDF_Object * value,
    const GPDF_Object * id);

/* Try a password, in UTF-8, in the encodings writers use. */
GPDF_Result gpdf_security_try(
    GPDF_Doc * doc, const char * password, size_t length);

/* Try a recipient's credential: GPDF_ERR_MISMATCH where it opens nothing. */
GPDF_Result gpdf_security_try_credential(
    GPDF_Doc * doc, const GPDF_Credential * credential);

/* Whether the method no longer holds (GPDF_Encryption `weak`). */
bool gpdf_security_weak(const gpdf_Security * security);

/*
 * A handler for a document about to be written, with a new key: of revision 6,
 * or the public-key one where `options` names recipients.  The dictionary is
 * made in `arena`.
 */
GPDF_Result gpdf_security_make(const GPDF_Allocator * allocator,
    GPDF_Arena * arena, const GPDF_EncryptOptions * options,
    GPDF_Random random, void * context, gpdf_Security ** out);

/* A copy of a handler to write with, its dictionary in `arena`. */
GPDF_Result gpdf_security_copy(const GPDF_Allocator * allocator,
    GPDF_Arena * arena, const gpdf_Security * security, unsigned depth,
    gpdf_Security ** out);

/* How the data of a stream of this dictionary is encrypted. */
GPDF_CryptMethod gpdf_security_stream_method(
    const gpdf_Security * security, const GPDF_Object * dictionary);

/*
 * An object of number `ref` with its strings, and a stream's data, decrypted:
 * `object` itself where nothing is.  `*sound` is cleared where something did
 * not decrypt cleanly.
 */
GPDF_Result gpdf_security_open(const gpdf_Security * security,
    GPDF_Arena * arena, GPDF_Ref ref, const GPDF_Object * object,
    unsigned depth, const GPDF_Object ** out, bool * sound);

/* An object with its strings encrypted.  A stream's data is left, for
 * gpdf_crypt_encrypt() once it is in the form written. */
GPDF_Result gpdf_security_close(const gpdf_Security * security,
    GPDF_Arena * arena, GPDF_Ref ref, const GPDF_Object * object,
    unsigned depth, GPDF_Random random, void * context,
    const GPDF_Object ** out);

#endif // GHOTI_IO_GPDF_SRC_CRYPT_SECURE_H
