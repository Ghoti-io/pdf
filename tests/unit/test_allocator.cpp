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
 * The default allocator.
 */

#include <ghoti.io/pdf/allocator.h>

#include <gtest/gtest.h>

TEST(Allocator, DefaultIsCompleteAndAllocates) {
  const GPDF_Allocator * a = gpdf_allocator_default();
  ASSERT_NE(a, nullptr);
  void * p = a->malloc_fn(a->ctx, 16);
  ASSERT_NE(p, nullptr);
  p = a->realloc_fn(a->ctx, p, 32);
  ASSERT_NE(p, nullptr);
  a->free_fn(a->ctx, p);
  p = a->calloc_fn(a->ctx, 4, 4);
  ASSERT_NE(p, nullptr);
  a->free_fn(a->ctx, p);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
