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
 * Content streams taken apart into operators, and a page's streams joined.
 */

#include "../files.hpp"

#include <gtest/gtest.h>

using namespace files;

namespace {

/** Each operator as `operands name`, one to a line; image data in brackets. */
string read(const string & data, std::vector<GPDF_DiagnosticCode> * codes =
                nullptr, const GPDF_Allocator * allocator = nullptr,
    GPDF_Result * result = nullptr) {
  GPDF_Diagnostics * diagnostics = nullptr;
  GPDF_Content * content = nullptr;
  string out;
  GPDF_Result r = gpdf_diagnostics_create(nullptr, 100, &diagnostics);
  EXPECT_EQ(r, GPDF_OK);
  r = gpdf_content_create(
      allocator, nullptr, diagnostics, data.data(), data.size(), &content);
  while (r == GPDF_OK) {
    GPDF_Operation op = {};
    r = gpdf_content_next(content, &op);
    if (r != GPDF_OK || !op.name) {
      break;
    }
    for (size_t i = 0; i < op.count; i++) {
      char * text = nullptr;
      size_t length = 0;
      r = gpdf_object_dump(allocator, op.operands[i], &text, &length);
      if (r != GPDF_OK) {
        break;
      }
      out += string(text, length) + " ";
      const GPDF_Allocator * a =
          allocator ? allocator : gpdf_allocator_default();
      a->free_fn(a->ctx, text);
    }
    out += string(op.name);
    if (op.image) {
      out += " [" +
          string(reinterpret_cast<const char *>(op.image), op.image_length) +
          "]";
    }
    out += "\n";
  }
  if (codes) {
    for (size_t i = 0; i < gpdf_diagnostics_count(diagnostics); i++) {
      codes->push_back(gpdf_diagnostics_get(diagnostics, i)->code);
    }
  }
  if (result) {
    *result = r;
  }
  else {
    EXPECT_EQ(r, GPDF_OK);
  }
  gpdf_content_destroy(content);
  gpdf_diagnostics_destroy(diagnostics);
  return out;
}

TEST(Content, OperatorsAndTheirOperands) {
  EXPECT_EQ(read("q 1 0 0 1 .5 -2 cm /N gs [3 2] 0 d (a) Tj true x Q"),
      "q\n1 0 0 1 0.5 -2 cm\n/N gs\n[3 2] 0 d\n(a) Tj\ntrue x\nQ\n");
}

TEST(Content, ARunOfNumbersIsNotAReference) {
  EXPECT_EQ(read("1 0 0 RG 10 0 R"), "1 0 0 RG\n10 0 R\n");
}

TEST(Content, AStrayDelimiterIsPassedOverAndReported) {
  std::vector<GPDF_DiagnosticCode> codes;
  EXPECT_EQ(read("1 ) 2 m ] l", &codes), "1 2 m\nl\n");
  ASSERT_EQ(codes.size(), 2u);
  EXPECT_EQ(codes[0], GPDF_DIAG_CONTENT_SYNTAX);
}

TEST(Content, OperandsWithNoOperatorAreDropped) {
  std::vector<GPDF_DiagnosticCode> codes;
  EXPECT_EQ(read("f 1 2", &codes), "f\n");
  ASSERT_EQ(codes.size(), 1u);
  EXPECT_EQ(codes[0], GPDF_DIAG_CONTENT_OPERANDS);
}

TEST(Content, PastTheMostOperandsTheLastStay) {
  string data;
  for (int i = 0; i < GPDF_CONTENT_MAX_OPERANDS + 2; i++) {
    data += std::to_string(i) + " ";
  }
  std::vector<GPDF_DiagnosticCode> codes;
  const string out = read(data + "op", &codes);
  EXPECT_EQ(out.substr(0, 4), "2 3 ");
  EXPECT_EQ(codes.size(), 2u);
}

TEST(Content, AnInlineImageIsOneOperation) {
  /* Measured from its size: the data holds "EI " of its own. */
  EXPECT_EQ(read("BI /W 4 /H 1 /CS /G /BPC 8 ID EI x EI Q"),
      "<</W 4 /H 1 /CS /G /BPC 8>> BI [EI x]\nQ\n");
  EXPECT_EQ(read("BI /L 5 /F /Fl ID a EI EI Q"),
      "<</L 5 /F /Fl>> BI [a EI ]\nQ\n");
  EXPECT_EQ(read("BI /IM true /W 9 /H 1 ID ab\nEI Q"),
      "<</IM true /W 9 /H 1>> BI [ab]\nQ\n");
  /* Searched for: a filter and no length. */
  EXPECT_EQ(read("BI /F /AHx ID 00>\nEI Q"),
      "<</F /AHx>> BI [00>]\nQ\n");
  /* A length that does not end at EI is not believed. */
  EXPECT_EQ(read("BI /L 2 ID abcd EI Q"), "<</L 2>> BI [abcd]\nQ\n");
}

TEST(Content, AnInlineImageThatDoesNotEndTakesTheRest) {
  std::vector<GPDF_DiagnosticCode> codes;
  EXPECT_EQ(read("BI /F /AHx ID 0000", &codes), "<</F /AHx>> BI [0000]\n");
  EXPECT_EQ(codes.size(), 1u);
}

TEST(Content, EveryAllocationMayFail) {
  const string data = "q [1 2] 0 d (abc) Tj BI /W 1 /H 1 /CS /G ID a EI Q";
  const string whole = read(data);
  for (size_t n = 0;; n++) {
    Failing failing;
    failing.left = n;
    GPDF_Result result = GPDF_OK;
    const string out = read(data, nullptr, &failing.allocator, &result);
    EXPECT_EQ(failing.live, 0u) << n;
    if (!failing.failed) {
      EXPECT_EQ(out, whole);
      break;
    }
    EXPECT_EQ(result, GPDF_ERR_OOM) << n;
  }
}

TEST(Content, APagesStreamsAreJoined) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES,
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 10 10] "
      "/Contents [4 0 R 7 0 R 9 5 6 0 R]>>",
      stream("", "q"), "null", stream("", "Q"), "null"}));
  ASSERT_EQ(l.result, GPDF_OK);
  GPDF_Page page = {};
  ASSERT_EQ(gpdf_doc_page(l.doc, 0, &page), GPDF_OK);
  GPDF_Decoded decoded = {};
  ASSERT_EQ(gpdf_doc_page_content(l.doc, &page, nullptr, &decoded), GPDF_OK);
  EXPECT_EQ(string(reinterpret_cast<char *>(decoded.data), decoded.length),
      "q\nQ\n");
  gpdf_decoded_clear(&decoded, nullptr);
  /* The number 9 is no stream. */
  EXPECT_TRUE(l.reported(GPDF_DIAG_CONTENT_SYNTAX));
}

TEST(Content, APageWithNoContentGivesNone) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}));
  GPDF_Page page = {};
  ASSERT_EQ(gpdf_doc_page(l.doc, 0, &page), GPDF_OK);
  GPDF_Decoded decoded = {};
  ASSERT_EQ(gpdf_doc_page_content(l.doc, &page, nullptr, &decoded), GPDF_OK);
  EXPECT_EQ(decoded.length, 0u);
  gpdf_decoded_clear(&decoded, nullptr);
}

TEST(Content, JoinedStreamsAreHeldToTheDecodedLimit) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_decoded_bytes = 10;
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES,
                "<</Type /Page /Parent 2 0 R /MediaBox [0 0 10 10] "
                "/Contents [4 0 R 4 0 R]>>",
                stream("", "123456")}),
      nullptr, &limits);
  GPDF_Page page = {};
  ASSERT_EQ(gpdf_doc_page(l.doc, 0, &page), GPDF_OK);
  GPDF_Decoded decoded = {};
  EXPECT_EQ(gpdf_doc_page_content(l.doc, &page, nullptr, &decoded), GPDF_ERR_LIMIT);
}

TEST(Content, NullArgumentsAreRefused) {
  GPDF_Content * content = nullptr;
  EXPECT_EQ(gpdf_content_create(nullptr, nullptr, nullptr, nullptr, 1, &content),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_content_next(nullptr, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_page_content(nullptr, nullptr, nullptr, nullptr), GPDF_ERR_INVALID);
  gpdf_content_destroy(nullptr);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
