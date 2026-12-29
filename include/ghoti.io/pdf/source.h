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
 * @file source.h
 *
 * Where a document's bytes come from.
 *
 * A source is read at any position, so a file need not be held in memory.  The
 * library opens nothing: the caller gives a buffer, or a function that reads.
 * A pipe or a socket is buffered by the caller first.
 *
 * This is the input the other Ghoti.io libraries call a stream; in PDF a stream
 * is a kind of object.
 */

#ifndef GHOTI_IO_GPDF_SOURCE_H
#define GHOTI_IO_GPDF_SOURCE_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A source of bytes. */
typedef struct GPDF_Source GPDF_Source;

/**
 * Read up to `size` bytes at `offset`.
 *
 * Set `*got` to what was read and return ::GPDF_OK.  Fewer than asked for is
 * not an error and the rest is asked for again; none at all, before the size the
 * source was made with, is one.  Any other result is passed on to whoever was
 * reading.
 */
typedef GPDF_Result (*GPDF_ReadAt)(void * context, uint64_t offset,
    void * buffer, size_t size, size_t * got);

/**
 * A source over a buffer, which is borrowed and must outlive the source.
 *
 * @param allocator Allocates the source; NULL for the default.
 * @param data The bytes; may be NULL only when `size` is 0.
 * @param size How many.
 * @param out Receives the source.
 * @return ::GPDF_OK, ::GPDF_ERR_INVALID or ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_source_create_memory(
    const GPDF_Allocator * allocator, const void * data, size_t size,
    GPDF_Source ** out);

/**
 * A source that reads through a function.
 *
 * @param allocator Allocates the source; NULL for the default.
 * @param read_at Reads.
 * @param context Passed to it.
 * @param size The bytes there are to read.
 * @param out Receives the source.
 * @return ::GPDF_OK, ::GPDF_ERR_INVALID or ::GPDF_ERR_OOM.
 */
GPDF_API GPDF_Result gpdf_source_create_callbacks(
    const GPDF_Allocator * allocator, GPDF_ReadAt read_at, void * context,
    uint64_t size, GPDF_Source ** out);

/**
 * The first `length` bytes of another source, which is borrowed: a file as of
 * one of its revisions (::gpdf_doc_revision_length).
 */
GPDF_API GPDF_Result gpdf_source_create_slice(const GPDF_Allocator * allocator,
    GPDF_Source * source, uint64_t length, GPDF_Source ** out);

/** The bytes in a source; 0 for NULL. */
GPDF_API uint64_t gpdf_source_size(const GPDF_Source * source);

/** Free a source.  NULL is allowed. */
GPDF_API void gpdf_source_destroy(GPDF_Source * source);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_SOURCE_H
