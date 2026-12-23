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
 * Result strings.
 */

#include <ghoti.io/pdf/macros.h>

#include <ghoti.io/pdf/core.h>

const char * gpdf_result_string(GPDF_Result result) {
  switch (result) {
  case GPDF_OK:
    return "No error";
  case GPDF_ERR_IO:
    return "I/O error";
  case GPDF_ERR_FORMAT:
    return "Invalid format";
  case GPDF_ERR_UNSUPPORTED:
    return "Unsupported feature";
  case GPDF_ERR_LIMIT:
    return "Limit exceeded";
  case GPDF_ERR_CORRUPT:
    return "Corrupt data";
  case GPDF_ERR_OOM:
    return "Out of memory";
  case GPDF_ERR_INVALID:
    return "Invalid argument";
  case GPDF_ERR_INTERNAL:
    return "Internal error";
  case GPDF_ERR_MISMATCH:
    return "Password, digest or signature mismatch";
  case GPDF_RESULT_COUNT:
    break;
  }
  return "Unknown error";
}
