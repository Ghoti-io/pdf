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
 * @file namespace.h
 *
 * Maps every public name of this library into its version namespace.
 *
 * Kept in one file rather than beside each declaration: a type rename has to be
 * in effect before any struct tag that uses the name.
 *
 * `make check-symbols` fails if an exported symbol is missing from this list.
 */

#ifndef GHOTI_IO_GPDF_NAMESPACE_H
#define GHOTI_IO_GPDF_NAMESPACE_H

#include <ghoti.io/pdf/libver.h>

/// @cond HIDDEN_SYMBOLS

/* Public types. GCU_* names are cutil's, and cutil has already renamed them. */
#define GPDF_Allocator GHOTIIO_PDF(GPDF_Allocator)
#define GPDF_Limits GHOTIIO_PDF(GPDF_Limits)
#define GPDF_Result GHOTIIO_PDF(GPDF_Result)

/* Public functions. */
#define gpdf_allocator_default GHOTIIO_PDF(gpdf_allocator_default)
#define gpdf_limits_default GHOTIIO_PDF(gpdf_limits_default)
#define gpdf_result_string GHOTIIO_PDF(gpdf_result_string)
#define gpdf_version_number GHOTIIO_PDF(gpdf_version_number)
#define gpdf_version_string GHOTIIO_PDF(gpdf_version_string)

/// @endcond

#endif // GHOTI_IO_GPDF_NAMESPACE_H
