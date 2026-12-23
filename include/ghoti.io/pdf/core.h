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
 * @file core.h
 *
 * Result codes and the version this build reports.
 */

#ifndef GHOTI_IO_GPDF_CORE_H
#define GHOTI_IO_GPDF_CORE_H

#include <ghoti.io/pdf/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Result of an operation.
 *
 * Zero is success. ::GPDF_RESULT_COUNT closes the enum so that a test can check
 * the string table is complete. This is the vocabulary the Ghoti.io libraries
 * share, in their order, followed by ::GPDF_ERR_MISMATCH.
 *
 * ::GPDF_ERR_MISMATCH is the answer to a wrong password, or to a digest or
 * signature that does not match. Folding it into ::GPDF_ERR_INVALID would make
 * "the caller passed NULL" and "the password is wrong" one result.
 */
typedef enum {
  GPDF_OK = 0,          ///< Operation succeeded.
  GPDF_ERR_IO,          ///< A read, a write or an operating-system call failed.
  GPDF_ERR_FORMAT,      ///< The input is not in a format this library handles.
  GPDF_ERR_UNSUPPORTED, ///< A feature this library does not implement.
  GPDF_ERR_LIMIT,       ///< A limit was exceeded; nothing is truncated instead.
  GPDF_ERR_CORRUPT,     ///< The format is right and the bytes are wrong.
  GPDF_ERR_OOM,         ///< The allocator returned NULL.
  GPDF_ERR_INVALID,     ///< A caller-supplied argument is wrong.
  GPDF_ERR_INTERNAL,    ///< The library's own invariant failed; a bug.
  GPDF_ERR_MISMATCH,    ///< A password, digest or signature did not match.
  GPDF_RESULT_COUNT     ///< Number of result codes; not itself one.
} GPDF_Result;

/**
 * @brief Convert a result code to a human-readable string.
 *
 * @param result The result code, including a value outside the enum.
 * @return A static description, never NULL; it must not be freed. Every code
 *         has its own, and a value outside the enum is "Unknown error".
 */
GPDF_API const char * gpdf_result_string(GPDF_Result result);

/**
 * @brief The version of the library that is linked.
 *
 * ::GPDF_VERSION_STRING is the version of the headers a program was compiled
 * against; this is the version of the library it runs with.
 *
 * @return A static string such as "1.2.3", never NULL.
 */
GPDF_API const char * gpdf_version_string(void);

/**
 * @brief The linked library's version, packed as ::GPDF_MAKE_VERSION.
 *
 * @return The packed version, which compares with `<` and `==`.
 */
GPDF_API unsigned gpdf_version_number(void);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_CORE_H
