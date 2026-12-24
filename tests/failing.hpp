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
 * @file failing.hpp
 *
 * An allocator that fails after a number of allocations, and counts what it
 * has given out, for tests that fail each allocation in turn.
 */

#ifndef GHOTI_IO_GPDF_TESTS_FAILING_HPP
#define GHOTI_IO_GPDF_TESTS_FAILING_HPP

#include <ghoti.io/pdf/pdf.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>

struct Failing {
  size_t left = SIZE_MAX;
  size_t live = 0;
  bool failed = false;
  GPDF_Allocator allocator;

  Failing() {
    allocator = {this, [](void * c, size_t n) { return self(c)->take(malloc(n ? n : 1), n); },
        [](void * c, size_t n, size_t s) {
          Failing * f = self(c);
          if (!f->may()) {
            return static_cast<void *>(nullptr);
          }
          f->live++;
          return calloc(n ? n : 1, s ? s : 1);
        },
        [](void * c, void * p, size_t n) {
          Failing * f = self(c);
          if (!f->may()) {
            return static_cast<void *>(nullptr);
          }
          if (!p) {
            f->live++;
          }
          return realloc(p, n ? n : 1);
        },
        [](void * c, void * p) {
          if (p) {
            self(c)->live--;
          }
          free(p);
        }};
  }
  static Failing * self(void * c) {
    return static_cast<Failing *>(c);
  }
  bool may() {
    if (!left) {
      failed = true;
      return false;
    }
    left--;
    return true;
  }
  void * take(void * p, size_t) {
    if (!may()) {
      free(p);
      return nullptr;
    }
    live++;
    return p;
  }
};

#endif // GHOTI_IO_GPDF_TESTS_FAILING_HPP
