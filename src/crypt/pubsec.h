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
 * The public-key security handler's algorithms, on bytes.
 */

#ifndef GHOTI_IO_GPDF_SRC_CRYPT_PUBSEC_H
#define GHOTI_IO_GPDF_SRC_CRYPT_PUBSEC_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/crypt.h>
#include <ghoti.io/pdf/macros.h>
#include <ghoti.io/pdf/object.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What a recipient's message holds: the seed, and the permissions. */
#define GPDF_PUBSEC_PLAIN 24u

/*
 * Open one message.  GPDF_ERR_MISMATCH for whatever does not give the seed
 * and permissions, GPDF_ERR_UNSUPPORTED for an algorithm not done.  `*weak`
 * says the content cipher was a weak one.
 */
GPDF_Result gpdf_pubsec_open(const GPDF_Allocator * allocator,
    const void * cms, size_t length, const GPDF_Credential * credential,
    uint8_t plain[GPDF_PUBSEC_PLAIN], bool * weak);

/* Make one, of EnvelopedData, for `count` recipients: a string in `arena`. */
GPDF_Result gpdf_pubsec_seal(const GPDF_Allocator * allocator,
    const GPDF_Recipient * const * recipients, size_t count, bool oaep,
    const uint8_t plain[GPDF_PUBSEC_PLAIN], GPDF_Arena * arena,
    const GPDF_Object ** out);

/*
 * The file key: of the seed and every message in order (ISO 32000-1,
 * 7.6.4.3), by SHA-1, or by SHA-256 for version 5.
 */
GPDF_Result gpdf_pubsec_key(unsigned version, size_t key_length,
    bool encrypt_metadata, const uint8_t seed[20],
    const GPDF_Object * const * messages, size_t count, uint8_t key[32]);

#endif // GHOTI_IO_GPDF_SRC_CRYPT_PUBSEC_H
