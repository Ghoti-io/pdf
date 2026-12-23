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
 * @file allocator.h
 *
 * The allocator abstraction: cutil's ::GCU_Allocator under a local name, so
 * that an allocator written for any Ghoti.io library works with all of them.
 */

#ifndef GHOTI_IO_GPDF_ALLOCATOR_H
#define GHOTI_IO_GPDF_ALLOCATOR_H

#include <ghoti.io/cutil/allocator.h>
#include <ghoti.io/pdf/macros.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Allocator interface used by the library.
 *
 * All function pointers must be non-NULL. Each receives the `ctx` pointer from
 * the struct as its first argument. `calloc_fn` must treat overflow of
 * `nitems * size` as a failure, and a zero-size request should return a usable
 * non-NULL pointer, so that NULL always means failure.
 */
typedef GCU_Allocator GPDF_Allocator;

/**
 * @brief Get the default allocator (stdlib-backed).
 *
 * @return Pointer to a process-global allocator instance.
 */
GPDF_API const GPDF_Allocator * gpdf_allocator_default(void);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GPDF_ALLOCATOR_H
