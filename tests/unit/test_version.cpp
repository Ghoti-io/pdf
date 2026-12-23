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
 * The version the library reports.
 */

#include <ghoti.io/pdf/pdf.h>

#include <gtest/gtest.h>
#include <string>

TEST(Version, StringMatchesTheHeaders) {
  EXPECT_STREQ(gpdf_version_string(), GPDF_VERSION_STRING);
  EXPECT_FALSE(std::string(gpdf_version_string()).empty());
}

TEST(Version, NumberIsThePackedComponents) {
  EXPECT_EQ(gpdf_version_number(),
      GPDF_MAKE_VERSION(
          GPDF_VERSION_MAJOR, GPDF_VERSION_MINOR, GPDF_VERSION_PATCH));
  EXPECT_EQ(GPDF_MAKE_VERSION(1, 2, 3), 0x010203u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
