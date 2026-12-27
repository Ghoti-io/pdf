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
 * Building small files in memory, for the tests of what a document says about
 * itself.
 */

#ifndef GHOTI_IO_GPDF_TESTS_FILES_HPP
#define GHOTI_IO_GPDF_TESTS_FILES_HPP

#include "failing.hpp"

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace files {

using std::string;

/** A file of the objects given, numbered from 1, the first the catalog. */
inline string file(
    const std::vector<string> & objects, const string & trailer = "") {
  string out = "%PDF-1.7\n";
  std::vector<size_t> offsets;
  for (size_t i = 0; i < objects.size(); i++) {
    offsets.push_back(out.size());
    out += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
  }
  const size_t at = out.size();
  out += "xref\n0 " + std::to_string(objects.size() + 1) +
      "\n0000000000 65535 f \n";
  for (size_t offset : offsets) {
    char line[32];
    snprintf(line, sizeof line, "%010zu 00000 n \n", offset);
    out += line;
  }
  out += "trailer\n<</Size " + std::to_string(objects.size() + 1) +
      " /Root 1 0 R" + trailer + ">>\nstartxref\n" + std::to_string(at) +
      "\n%%EOF\n";
  return out;
}

inline string stream(const string & dictionary, const string & data) {
  return "<<" + dictionary + " /Length " + std::to_string(data.size()) +
      ">>\nstream\n" + data + "\nendstream";
}

struct Loaded {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  GPDF_Result result = GPDF_ERR_INTERNAL;
  string bytes;

  explicit Loaded(const string & content,
      const GPDF_Allocator * allocator = nullptr,
      const GPDF_Limits * limits = nullptr)
      : bytes(content) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    GPDF_LoadOptions options = {};
    options.limits = limits;
    result = gpdf_doc_load(allocator, source, &options, &doc);
  }
  Loaded(const Loaded &) = delete;
  ~Loaded() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }

  bool reported(GPDF_DiagnosticCode code) const {
    const GPDF_Diagnostics * d = gpdf_doc_diagnostics(doc);
    for (size_t i = 0; i < gpdf_diagnostics_count(d); i++) {
      if (gpdf_diagnostics_get(d, i)->code == code) {
        return true;
      }
    }
    return false;
  }
};

/** The file written for a document, or the result's name in angle brackets. */
inline string saved(
    Loaded & l, GPDF_SaveMode mode = GPDF_SAVE_REWRITE) {
  GPDF_SaveOptions options = {};
  options.mode = mode;
  options.structure = GPDF_STRUCTURE_TABLE;
  uint8_t * data = nullptr;
  size_t length = 0;
  GPDF_Result r = gpdf_doc_save_to_memory(l.doc, &options, &data, &length);
  if (r != GPDF_OK) {
    return "<" + string(gpdf_result_string(r)) + ">";
  }
  string out(reinterpret_cast<char *>(data), length);
  free(data);
  return out;
}

inline bool holds(const string & text, const string & part) {
  return text.find(part) != string::npos;
}

inline string text(const char * s) {
  return s ? s : "(none)";
}

const string PAGES = "<</Type /Pages /Kids [3 0 R] /Count 1>>";
const string PAGE = "<</Type /Page /Parent 2 0 R /MediaBox [0 0 10 10]>>";

} // namespace files

#endif // GHOTI_IO_GPDF_TESTS_FILES_HPP
