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

#include <ghoti.io/pdf/limits.h>

#include <cstring>
#include <gtest/gtest.h>

TEST(Limits, DefaultsDoNotDependOnWhatTheCallerHad) {
  GPDF_Limits a;
  GPDF_Limits b;
  std::memset(&a, 0x00, sizeof a);
  std::memset(&b, 0xff, sizeof b);
  gpdf_limits_default(&a);
  gpdf_limits_default(&b);
  EXPECT_EQ(std::memcmp(&a, &b, sizeof a), 0);
}

TEST(Limits, EveryDefaultIsSet) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  EXPECT_GT(limits.max_file_bytes, 0u);
  EXPECT_GT(limits.max_objects, 0u);
  EXPECT_GT(limits.max_xref_sections, 0u);
  EXPECT_GT(limits.max_revisions, 0u);
  EXPECT_GT(limits.max_nesting, 0u);
  EXPECT_GT(limits.max_string_bytes, 0u);
  EXPECT_GT(limits.max_name_bytes, 0u);
  EXPECT_GT(limits.max_array_items, 0u);
  EXPECT_GT(limits.max_dict_entries, 0u);
  EXPECT_GT(limits.max_filters, 0u);
  EXPECT_GT(limits.max_stream_bytes, 0u);
  EXPECT_GT(limits.max_decoded_bytes, 0u);
  EXPECT_GT(limits.max_expansion_ratio, 0u);
  EXPECT_GT(limits.max_object_stream_entries, 0u);
  EXPECT_GT(limits.max_pages, 0u);
  EXPECT_GT(limits.max_repair_scan_bytes, 0u);
  EXPECT_GT(limits.max_reread_bytes, 0u);
  EXPECT_GT(limits.max_cache_bytes, 0u);
  EXPECT_GT(limits.max_signature_bytes, 0u);
  EXPECT_GT(limits.max_certificates, 0u);
  EXPECT_GT(limits.max_diagnostics, 0u);
}

TEST(Limits, TheOrderingsTheDefaultsRelyOn) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  EXPECT_LE(limits.max_stream_bytes, limits.max_decoded_bytes);
  EXPECT_LE(limits.max_object_stream_entries, limits.max_objects);
}

TEST(Limits, NullIsIgnored) {
  gpdf_limits_default(nullptr);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
