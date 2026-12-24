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
 * The default limits.
 */

#include <ghoti.io/pdf/macros.h>

#include <ghoti.io/pdf/limits.h>

#include <string.h>

void gpdf_limits_default(GPDF_Limits * limits) {
  if (!limits) {
    return;
  }
  memset(limits, 0, sizeof *limits);
  limits->max_file_bytes = (uint64_t)2 * 1024 * 1024 * 1024;
  limits->max_objects = 8388607u;
  limits->max_xref_sections = 4096u;
  limits->max_revisions = 1024u;
  limits->max_nesting = 256u;
  limits->max_string_bytes = 16u * 1024u * 1024u;
  limits->max_name_bytes = 4096u;
  limits->max_array_items = 1048576u;
  limits->max_dict_entries = 65536u;
  limits->max_filters = 16u;
  limits->max_stream_bytes = (uint64_t)256 * 1024 * 1024;
  limits->max_decoded_bytes = (uint64_t)1024 * 1024 * 1024;
  limits->max_expansion_ratio = 2048u;
  limits->max_object_stream_entries = 1048576u;
  limits->max_pages = 1048576u;
  limits->max_repair_scan_bytes = (uint64_t)256 * 1024 * 1024;
  limits->max_reread_bytes = (uint64_t)1024 * 1024 * 1024;
  limits->max_cache_bytes = (uint64_t)256 * 1024 * 1024;
  limits->max_signature_bytes = 8u * 1024u * 1024u;
  limits->max_certificates = 1024u;
  limits->max_diagnostics = 1000u;
}
