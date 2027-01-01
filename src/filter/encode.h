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
 * @file encode.h
 *
 * What the writer uses directly.
 */

#ifndef GHOTI_IO_GPDF_SRC_FILTER_ENCODE_H
#define GHOTI_IO_GPDF_SRC_FILTER_ENCODE_H

#include <ghoti.io/pdf/allocator.h>
#include <ghoti.io/pdf/core.h>
#include <ghoti.io/pdf/macros.h>

#include <stddef.h>
#include <stdint.h>

/*
 * Predict `rows` rows of `width` bytes into `out`, which has one more byte a
 * row.  `back` is the bytes of one pixel.  `filter` is the PNG filter for every
 * row, or -1 to choose row by row.
 */
GPDF_Result gpdf_predict_png(const GPDF_Allocator * allocator,
    const uint8_t * data, size_t rows, size_t width, size_t back, int filter,
    uint8_t * out);

/* gpdf_encode() with ::GPDF_ENCODE_FLATE at `level`, 1 to 9, or 0 for the
 * compressor's default. */
GPDF_Result gpdf_flate(const GPDF_Allocator * allocator, const uint8_t * data,
    size_t length, int level, uint8_t ** out, size_t * out_length);

#endif // GHOTI_IO_GPDF_SRC_FILTER_ENCODE_H
