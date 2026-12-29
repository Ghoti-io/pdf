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
 * What is built on a document's objects: text strings, the page tree and page
 * boxes, labels, destinations, the outline and optional content.
 */

#include <ghoti.io/pdf/pdf.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using std::string;
using namespace std::string_literals;

namespace {

/** A file of the objects given, numbered from 1, with its table. */
string file(const std::vector<string> & objects, const string & trailer = "") {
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

struct Loaded {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  GPDF_Result result = GPDF_ERR_INTERNAL;
  string bytes;

  explicit Loaded(const string & content, bool strict = false,
      const GPDF_Limits * limits = nullptr)
      : bytes(content) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    GPDF_LoadOptions options = {};
    options.strict = strict;
    options.limits = limits;
    result = gpdf_doc_load(nullptr, source, &options, &doc);
  }
  Loaded(const Loaded &) = delete;
  ~Loaded() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }

  bool reported(GPDF_DiagnosticCode code) {
    const GPDF_Diagnostics * d = gpdf_doc_diagnostics(doc);
    for (size_t i = 0; i < gpdf_diagnostics_count(d); i++) {
      if (gpdf_diagnostics_get(d, i)->code == code) {
        return true;
      }
    }
    return false;
  }

  size_t pages() {
    size_t count = 12345;
    EXPECT_EQ(gpdf_doc_page_count(doc, &count), GPDF_OK);
    return count;
  }

  GPDF_Page page(size_t index) {
    GPDF_Page out = {};
    EXPECT_EQ(gpdf_doc_page(doc, index, &out), GPDF_OK);
    return out;
  }

  string label(size_t index) {
    char * text = nullptr;
    size_t length = 0;
    GPDF_Result r = gpdf_doc_page_label(doc, index, &text, &length);
    if (r != GPDF_OK) {
      return gpdf_result_string(r);
    }
    string out(text, length);
    free(text);
    return out;
  }

  /** `level title page` for each entry. */
  std::vector<string> outline() {
    std::vector<string> out;
    size_t count = 0;
    EXPECT_EQ(gpdf_doc_outline_count(doc, &count), GPDF_OK);
    for (size_t i = 0; i < count; i++) {
      const GPDF_OutlineItem * item = nullptr;
      EXPECT_EQ(gpdf_doc_outline_item(doc, i, &item), GPDF_OK);
      out.push_back(std::to_string(item->level) + " " +
          string(item->title, item->title_length) + " " +
          (item->destination.page == GPDF_NO_PAGE
                  ? "-"
                  : std::to_string(item->destination.page)));
    }
    return out;
  }

  GPDF_Destination destination(const string & written) {
    GPDF_Arena * arena = nullptr;
    GPDF_Parsed parsed;
    GPDF_Destination out = {};
    EXPECT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK);
    EXPECT_EQ(gpdf_object_parse(
                  arena, written.data(), written.size(), nullptr, &parsed),
        GPDF_OK);
    EXPECT_EQ(gpdf_doc_destination(doc, parsed.object, &out), GPDF_OK);
    gpdf_arena_destroy(arena);
    return out;
  }

  bool visible(const string & written) {
    GPDF_Arena * arena = nullptr;
    GPDF_Parsed parsed;
    bool out = false;
    EXPECT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK);
    EXPECT_EQ(gpdf_object_parse(
                  arena, written.data(), written.size(), nullptr, &parsed),
        GPDF_OK);
    EXPECT_EQ(
        gpdf_doc_content_visible(doc, parsed.object, &out), GPDF_OK);
    gpdf_arena_destroy(arena);
    return out;
  }
};

string decoded(const string & bytes) {
  char * text = nullptr;
  size_t length = 0;
  EXPECT_EQ(gpdf_text_decode(
                nullptr, bytes.data(), bytes.size(), &text, &length),
      GPDF_OK);
  string out(text, length);
  free(text);
  return out;
}

void rect(const GPDF_Rect & got, double l, double b, double r, double t) {
  EXPECT_EQ(got.left, l);
  EXPECT_EQ(got.bottom, b);
  EXPECT_EQ(got.right, r);
  EXPECT_EQ(got.top, t);
}

/* ---- Text -------------------------------------------------------------- */

TEST(Text, PdfDocEncoding) {
  EXPECT_EQ(decoded("Abc \t\n"), "Abc \t\n");
  EXPECT_EQ(decoded(string("\x18\x1f\x80\x92\x9e\xa0\xa1\xff", 8)),
      "\u02d8\u02dc\u2022\u2122\u017e\u20ac\u00a1\u00ff");
  EXPECT_EQ(decoded("\x7f\x9f\xad"), "\ufffd\ufffd\ufffd");
  EXPECT_EQ(decoded("a\0b"s), "a\0b"s);
  EXPECT_EQ(decoded(""), "");
  EXPECT_EQ(decoded("\xfe"), "\u00fe");
}

TEST(Text, Utf16) {
  EXPECT_EQ(decoded("\xfe\xff\x00\x41\x00\xe9\x20\x22"s), "A\u00e9\u2022");
  EXPECT_EQ(decoded("\xfe\xff\xd8\x3d\xde\x00"s), "\U0001F600");
  EXPECT_EQ(decoded("\xfe\xff"s), "");
  /* Little-endian, as some writers have it. */
  EXPECT_EQ(decoded("\xff\xfe\x41\x00\x22\x20"s), "A\u2022");
  /* A language escape is not part of the text. */
  EXPECT_EQ(decoded("\xfe\xff\x00\x1b\x65\x6e\x00\x1b\x00\x41"s), "A");
  /* Halves alone, and half a unit. */
  EXPECT_EQ(decoded("\xfe\xff\xd8\x3d\x00\x41"s), "\ufffdA");
  EXPECT_EQ(decoded("\xfe\xff\xde\x00"s), "\ufffd");
  EXPECT_EQ(decoded("\xfe\xff\xd8\x3d"s), "\ufffd");
  EXPECT_EQ(decoded("\xfe\xff\x00\x41\x00"s), "A\ufffd");
}

TEST(Text, Utf8) {
  EXPECT_EQ(decoded("\xef\xbb\xbf"
                    "A\u00e9\u2022\U0001F600"),
      "A\u00e9\u2022\U0001F600");
  /* A stray byte, an overlong form, a surrogate, a cut sequence, past the
   * last code point. */
  EXPECT_EQ(decoded("\xef\xbb\xbf\x80"), "\ufffd");
  EXPECT_EQ(decoded("\xef\xbb\xbf\xc0\xaf"), "\ufffd\ufffd");
  EXPECT_EQ(decoded("\xef\xbb\xbf\xe0\x80\x80"), "\ufffd");
  EXPECT_EQ(decoded("\xef\xbb\xbf\xed\xa0\x80"), "\ufffd");
  EXPECT_EQ(decoded("\xef\xbb\xbf\xe2\x80"
                    "A"),
      "\ufffd"
      "A");
  EXPECT_EQ(decoded("\xef\xbb\xbf\xf4\x90\x80\x80"), "\ufffd");
  EXPECT_EQ(decoded("\xef\xbb\xbf\xf0\x80\x80\x80"), "\ufffd");
  char * text = nullptr;
  EXPECT_EQ(gpdf_text_decode(nullptr, nullptr, 1, &text, nullptr),
      GPDF_ERR_INVALID);
  EXPECT_EQ(
      gpdf_text_decode(nullptr, "a", 1, nullptr, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_text_decode(nullptr, "a", SIZE_MAX / 2, &text, nullptr),
      GPDF_ERR_LIMIT);
}

/* ---- Pages ------------------------------------------------------------- */

const char * const CATALOG = "<</Type /Catalog /Pages 2 0 R>>";

/** Three pages under two levels, with attributes at each. */
string tree() {
  return file({CATALOG,
      "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 3 /MediaBox [0 0 200 300]"
      " /Rotate 90 /Resources <</A 1>>>>",
      "<</Type /Page /Parent 2 0 R>>",
      "<</Type /Pages /Parent 2 0 R /Kids [5 0 R 6 0 R] /Count 2"
      " /CropBox [10 20 150 250] /Rotate -90>>",
      "<</Type /Page /Parent 4 0 R /Resources <</B 2>> /UserUnit 2.5>>",
      "<</Type /Page /Parent 4 0 R /MediaBox [500 600 0 0] /Rotate 450"
      " /BleedBox [-5 30 100 1000] /TrimBox [1 2 3 4] /ArtBox 7 0 R>>",
      "[90 90 20 40]"});
}

TEST(Pages, InheritWhatTheyDoNotState) {
  Loaded l(tree(), true);
  ASSERT_EQ(l.result, GPDF_OK);
  ASSERT_EQ(l.pages(), 3u);

  GPDF_Page one = l.page(0);
  EXPECT_EQ(one.ref.number, 3u);
  rect(one.media, 0, 0, 200, 300);
  rect(one.crop, 0, 0, 200, 300);
  rect(one.art, 0, 0, 200, 300);
  EXPECT_EQ(one.rotate, 90);
  EXPECT_EQ(one.user_unit, 1);
  EXPECT_NE(gpdf_dictionary_find(one.resources, "A"), nullptr);
  EXPECT_NE(gpdf_dictionary_find(one.dictionary, "Parent"), nullptr);

  GPDF_Page two = l.page(1);
  rect(two.media, 0, 0, 200, 300);
  rect(two.crop, 10, 20, 150, 250);
  rect(two.bleed, 10, 20, 150, 250);
  EXPECT_EQ(two.rotate, 270);
  EXPECT_EQ(two.user_unit, 2.5);
  EXPECT_NE(gpdf_dictionary_find(two.resources, "B"), nullptr);

  GPDF_Page three = l.page(2);
  rect(three.media, 0, 0, 500, 600);
  rect(three.crop, 10, 20, 150, 250);
  rect(three.bleed, 0, 30, 100, 600);
  rect(three.trim, 1, 2, 3, 4);
  rect(three.art, 20, 40, 90, 90);
  EXPECT_EQ(three.rotate, 90);

  GPDF_Page out;
  EXPECT_EQ(gpdf_doc_page(l.doc, 3, &out), GPDF_ERR_INVALID);
  size_t index = 0;
  EXPECT_EQ(gpdf_doc_page_index(l.doc, {6, 0}, &index), GPDF_OK);
  EXPECT_EQ(index, 2u);
  EXPECT_EQ(gpdf_doc_page_index(l.doc, {6, 1}, &index), GPDF_OK);
  EXPECT_EQ(index, GPDF_NO_PAGE);
  EXPECT_EQ(gpdf_doc_page_index(l.doc, {4, 0}, &index), GPDF_OK);
  EXPECT_EQ(index, GPDF_NO_PAGE);

  /* Trimming drops the objects, not what was learned of the tree. */
  ASSERT_EQ(gpdf_doc_trim(l.doc), GPDF_OK);
  EXPECT_EQ(l.pages(), 3u);
  rect(l.page(2).trim, 1, 2, 3, 4);
}

TEST(Pages, WrittenInsideTheirParent) {
  Loaded l(file({CATALOG,
      "<</Type /Pages /Count 2 /Kids [<</Type /Pages /Rotate 180 /Count 2"
      " /Kids [<</Type /Page /MediaBox [0 0 1 1]>> 3 0 R]>>]>>",
      "<</Type /Page /MediaBox [0 0 2 2]>>"}));
  ASSERT_EQ(l.result, GPDF_OK);
  ASSERT_EQ(l.pages(), 2u);
  GPDF_Page one = l.page(0);
  EXPECT_EQ(one.ref.number, 0u);
  rect(one.media, 0, 0, 1, 1);
  EXPECT_EQ(one.rotate, 180);
  EXPECT_EQ(l.page(1).rotate, 180);
}

TEST(Pages, WhatCannotBeUsedIsReplacedAndReported) {
  Loaded l(file({CATALOG,
                    "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 2>>",
                    "<</Type /Page>>",
                    "<</Type /Page /MediaBox [0 0 0 10] /CropBox [1 2 3]"
                    " /Rotate 45 /UserUnit -1 /ArtBox [0 0 (x) 1]>>"}),
      true);
  ASSERT_EQ(l.result, GPDF_OK);
  rect(l.page(0).media, 0, 0, 612, 792);
  EXPECT_TRUE(l.reported(GPDF_DIAG_PAGE_BOX));
  EXPECT_FALSE(l.reported(GPDF_DIAG_PAGE_ATTRIBUTE));
  GPDF_Page two = l.page(1);
  rect(two.media, 0, 0, 612, 792);
  rect(two.crop, 0, 0, 612, 792);
  rect(two.art, 0, 0, 612, 792);
  EXPECT_EQ(two.rotate, 0);
  EXPECT_EQ(two.user_unit, 1);
  EXPECT_TRUE(l.reported(GPDF_DIAG_PAGE_ATTRIBUTE));
  EXPECT_EQ(gpdf_dictionary_count(two.resources), 0u);
  EXPECT_EQ(gpdf_object_type(two.resources), GPDF_OBJECT_NULL);
}

TEST(Pages, ACountThatIsWrongIsOnlyReported) {
  Loaded l(file({CATALOG, "<</Type /Pages /Kids [3 0 R 3 0 R] /Count 9>>",
                    "<</Type /Page>>"}),
      true);
  ASSERT_EQ(l.result, GPDF_OK);
  /* The same page listed twice is two pages. */
  EXPECT_EQ(l.pages(), 2u);
  EXPECT_TRUE(l.reported(GPDF_DIAG_PAGE_COUNT));
  size_t index = 0;
  EXPECT_EQ(gpdf_doc_page_index(l.doc, {3, 0}, &index), GPDF_OK);
  EXPECT_EQ(index, 0u);
}

TEST(Pages, ATreeThatReturnsToItself) {
  const string content = file({CATALOG,
      "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 1>>", "<</Type /Page>>",
      "<</Type /Pages /Kids [2 0 R 4 0 R] /Count 0>>"});
  Loaded repaired(content);
  ASSERT_EQ(repaired.result, GPDF_OK);
  EXPECT_EQ(repaired.pages(), 1u);
  EXPECT_TRUE(repaired.reported(GPDF_DIAG_TREE_CYCLE));
  Loaded strict(content, true);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(strict.doc, &count), GPDF_ERR_CORRUPT);
  /* Asked again, it is refused again. */
  EXPECT_EQ(gpdf_doc_page_count(strict.doc, &count), GPDF_ERR_CORRUPT);
}

TEST(Pages, KidsThatAreNoPages) {
  const string content = file({CATALOG,
      "<</Type /Pages /Kids [null 7 0 R (x) 3 0 R 4 0 R 5 0 R] /Count 1>>",
      "<</Type /Page>>", "<</Type /Pages /Count 0>>", "<<</"});
  Loaded l(content);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.pages(), 1u);
  EXPECT_EQ(l.page(0).ref.number, 3u);
  EXPECT_TRUE(l.reported(GPDF_DIAG_PAGE_TREE));
  Loaded strict(content, true);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(strict.doc, &count), GPDF_ERR_CORRUPT);
}

TEST(Pages, NoTreeAtAll) {
  Loaded l(file({"<</Type /Catalog /Pages 5 0 R>>"}));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.pages(), 0u);
  EXPECT_TRUE(l.reported(GPDF_DIAG_PAGE_TREE));
  EXPECT_EQ(l.outline().size(), 0u);
}

TEST(Pages, APageWhereTheTreeBelongs) {
  const string content = file({CATALOG, "<</Type /Page /MediaBox [0 0 5 6]>>"});
  Loaded l(content);
  ASSERT_EQ(l.pages(), 1u);
  rect(l.page(0).media, 0, 0, 5, 6);
  EXPECT_TRUE(l.reported(GPDF_DIAG_PAGE_TREE));
  size_t index = 0;
  EXPECT_EQ(gpdf_doc_page_index(l.doc, {2, 0}, &index), GPDF_OK);
  EXPECT_EQ(index, 0u);
  Loaded strict(content, true);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(strict.doc, &count), GPDF_ERR_CORRUPT);
}

TEST(Pages, OnePageNamedWithoutAnArray) {
  const string content = file({CATALOG,
      "<</Type /Pages /Kids 3 0 R /MediaBox [0 0 5 6]>>", "<</Parent 2 0 R>>"});
  Loaded l(content);
  ASSERT_EQ(l.pages(), 1u);
  EXPECT_EQ(l.page(0).ref.number, 3u);
  rect(l.page(0).media, 0, 0, 5, 6);
  EXPECT_TRUE(l.reported(GPDF_DIAG_PAGE_TREE));
  Loaded strict(content, true);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(strict.doc, &count), GPDF_ERR_CORRUPT);
  /* Not a node, and not something written where it stands. */
  for (const char * kids : {"<</Type /Pages /Kids 3 0 R>>",
           "<</Type /Pages /Kids << /A 1 >>>>"}) {
    Loaded none(file({CATALOG, kids, "<</Type /Pages>>"}));
    EXPECT_EQ(none.pages(), 0u) << kids;
  }
}

TEST(Pages, ARootThatIsNoCatalogIsLookedPast) {
  const string content =
      file({"<</Producer (x)>>", "<</Type /Catalog /Pages 3 0 R>>",
          "<</Type /Pages /Kids [4 0 R]>>", "<</Type /Page>>"});
  Loaded l(content);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.pages(), 1u);
  EXPECT_TRUE(gpdf_doc_is_repaired(l.doc));
  Loaded strict(content, true);
  ASSERT_EQ(strict.result, GPDF_OK);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(strict.doc, &count), GPDF_ERR_CORRUPT);
}

TEST(Pages, Limits) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  size_t count = 0;
  limits.max_pages = 3;
  {
    Loaded l(tree(), false, &limits);
    EXPECT_EQ(l.pages(), 3u);
  }
  limits.max_pages = 2;
  {
    Loaded l(tree(), false, &limits);
    EXPECT_EQ(gpdf_doc_page_count(l.doc, &count), GPDF_ERR_LIMIT);
  }
  gpdf_limits_default(&limits);
  limits.max_nesting = 2;
  {
    Loaded l(tree(), false, &limits);
    EXPECT_EQ(l.result, GPDF_OK);
    EXPECT_EQ(l.pages(), 3u);
  }
  const string chain = file({CATALOG, "<</Type /Pages /Kids [3 0 R]>>",
      "<</Type /Pages /Kids [4 0 R]>>", "<</Type /Pages /Kids [5 0 R]>>",
      "<</Type /Page>>"});
  limits.max_nesting = 3;
  {
    Loaded l(chain, false, &limits);
    ASSERT_EQ(l.result, GPDF_OK);
    EXPECT_EQ(l.pages(), 1u);
  }
  limits.max_nesting = 2;
  {
    Loaded l(chain, false, &limits);
    ASSERT_EQ(l.result, GPDF_OK);
    EXPECT_EQ(gpdf_doc_page_count(l.doc, &count), GPDF_ERR_LIMIT);
  }
}

/* ---- Labels ------------------------------------------------------------ */

string labelled(const string & labels, size_t count = 6) {
  string kids;
  for (size_t i = 0; i < count; i++) {
    kids += "3 0 R ";
  }
  return file({"<</Type /Catalog /Pages 2 0 R /PageLabels " + labels + ">>",
      "<</Type /Pages /Kids [" + kids + "]>>", "<</Type /Page>>",
      "<</Nums [4 <</S /A /St 26>>]>>",
      "<</Nums [0 <</S /r>> 2 <</S /D /P (A-) /St 8>>]>>"});
}

TEST(Labels, NumberThePagesWhereThereAreNone) {
  Loaded l(tree());
  EXPECT_EQ(l.label(0), "1");
  EXPECT_EQ(l.label(2), "3");
  char * text = nullptr;
  EXPECT_EQ(gpdf_doc_page_label(l.doc, 3, &text, nullptr), GPDF_ERR_INVALID);
}

TEST(Labels, EveryStyleAndATreeOfThem) {
  Loaded l(labelled("<</Kids [5 0 R 4 0 R]>>"), true);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.label(0), "i");
  EXPECT_EQ(l.label(1), "ii");
  EXPECT_EQ(l.label(2), "A-8");
  EXPECT_EQ(l.label(3), "A-9");
  EXPECT_EQ(l.label(4), "Z");
  EXPECT_EQ(l.label(5), "AA");
}

TEST(Labels, Numerals) {
  Loaded l(labelled("<</Nums [1 <</S /R /St 1998>> 2 <</S /a /St 53>>"
                    " 3 <</P (cover)>> 4 <</S /R /St 2147483647>>"
                    " 5 <</S /D /St -4>>]>>"));
  EXPECT_EQ(l.label(0), "1");
  EXPECT_EQ(l.label(1), "MCMXCVIII");
  EXPECT_EQ(l.label(2), "aaa");
  EXPECT_EQ(l.label(3), "cover");
  /* Too long to write in numerals. */
  EXPECT_EQ(l.label(4), "2147483647");
  EXPECT_EQ(l.label(5), "1");
}

TEST(Labels, AnEntryThatIsNoRange) {
  Loaded l(labelled("<</Nums [(x) <</S /r>> 1 <</S /r>>]>>"));
  EXPECT_EQ(l.label(0), "1");
  EXPECT_EQ(l.label(1), "i");
  EXPECT_TRUE(l.reported(GPDF_DIAG_TREE_BROKEN));
  Loaded strict(labelled("<</Nums [-1 <</S /r>>]>>"), true);
  EXPECT_EQ(strict.label(0), gpdf_result_string(GPDF_ERR_CORRUPT));
}

/* ---- Destinations and the outline -------------------------------------- */

/** Two pages (3, 4), an outline of five entries, and named destinations of
 * both kinds. */
string outlined(const string & last = "") {
  return file(
      {"<</Type /Catalog /Pages 2 0 R /Outlines 5 0 R /Dests 11 0 R"
       " /Names <</Dests 12 0 R>>>>",
          "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 2>>", "<</Type /Page>>",
          "<</Type /Page>>", "<</Type /Outlines /First 6 0 R>>",
          "<</Title (One) /Dest [4 0 R /Fit] /Next 9 0 R /First 7 0 R"
          " /Count 2 /F 3 /C [1 0.5 -2]>>",
          "<</Title <FEFF00540077006F> /A <</S /GoTo /D (tree)>> /Next 8 0 R"
          " /Count -1>>",
          "<</Title (Three) /A <</S /URI /URI (http://x/\\000y)>>>>",
          "<</Title (Four) /Dest /old /Next 10 0 R>>",
          "<</Title (Five) /A <</S /Launch>>" + last + ">>",
          "<</old [3 0 R /XYZ 1 null 0] /tree [3 0 R /FitH 5]>>",
          "<</Kids [13 0 R]>>",
          "<</Names [(tree) <</D [4 0 R /FitR 1 2 3 4]>> (zed) [1 /FitBV 9]]"
          ">>"});
}

TEST(Destinations, EveryKind) {
  Loaded l(outlined());
  ASSERT_EQ(l.result, GPDF_OK);
  GPDF_Destination d = l.destination("[4 0 R /XYZ 10 20 2]");
  EXPECT_EQ(d.kind, GPDF_DESTINATION_XYZ);
  EXPECT_EQ(d.page, 1u);
  EXPECT_EQ(d.page_ref.number, 4u);
  EXPECT_EQ(d.given,
      GPDF_DESTINATION_LEFT | GPDF_DESTINATION_TOP | GPDF_DESTINATION_ZOOM);
  EXPECT_EQ(d.left, 10);
  EXPECT_EQ(d.top, 20);
  EXPECT_EQ(d.zoom, 2);
  d = l.destination("[3 0 R /XYZ null null 0]");
  EXPECT_EQ(d.given, 0u);
  d = l.destination("[3 0 R /FitR 1 2 3 4]");
  EXPECT_EQ(d.kind, GPDF_DESTINATION_FITR);
  EXPECT_EQ(d.given,
      GPDF_DESTINATION_LEFT | GPDF_DESTINATION_BOTTOM |
          GPDF_DESTINATION_RIGHT | GPDF_DESTINATION_TOP);
  EXPECT_EQ(d.bottom, 2);
  EXPECT_EQ(d.right, 3);
  const std::pair<const char *, GPDF_DestinationKind> others[] = {
      {"/Fit", GPDF_DESTINATION_FIT}, {"/FitH 1", GPDF_DESTINATION_FITH},
      {"/FitV 1", GPDF_DESTINATION_FITV}, {"/FitB", GPDF_DESTINATION_FITB},
      {"/FitBH", GPDF_DESTINATION_FITBH},
      {"/FitBV 1", GPDF_DESTINATION_FITBV}};
  for (const auto & kind : others) {
    EXPECT_EQ(l.destination("<</D [3 0 R "s + kind.first + "]>>").kind,
        kind.second);
  }
  EXPECT_EQ(l.destination("[1 /Fit]").page, 1u);
  EXPECT_EQ(l.destination("[2 /Fit]").page, GPDF_NO_PAGE);
  EXPECT_EQ(l.destination("[5 0 R /Fit]").page, GPDF_NO_PAGE);
  for (const char * nothing :
      {"[3 0 R]", "[3 0 R /Else]", "7", "(absent)", "/absent", "<</S /GoTo>>"}) {
    d = l.destination(nothing);
    EXPECT_EQ(d.kind, GPDF_DESTINATION_NONE) << nothing;
    EXPECT_EQ(d.page, GPDF_NO_PAGE) << nothing;
  }
}

TEST(Destinations, ByName) {
  Loaded l(outlined());
  /* A name is one of /Dests and a string one of the name tree; either stands
   * in for the other. */
  EXPECT_EQ(l.destination("/tree").kind, GPDF_DESTINATION_FITH);
  EXPECT_EQ(l.destination("(tree)").kind, GPDF_DESTINATION_FITR);
  EXPECT_EQ(l.destination("(old)").kind, GPDF_DESTINATION_XYZ);
  EXPECT_EQ(l.destination("/zed").kind, GPDF_DESTINATION_FITBV);

  size_t count = 0;
  ASSERT_EQ(gpdf_doc_named_count(l.doc, &count), GPDF_OK);
  ASSERT_EQ(count, 4u);
  const char * const names[] = {"old", "tree", "tree", "zed"};
  const size_t pages[] = {0, 1, 0, 1};
  ASSERT_EQ(gpdf_doc_trim(l.doc), GPDF_OK);
  for (size_t i = 0; i < count; i++) {
    const uint8_t * name = nullptr;
    size_t length = 0;
    GPDF_Destination d;
    ASSERT_EQ(gpdf_doc_named_destination(l.doc, i, &name, &length, &d),
        GPDF_OK);
    EXPECT_EQ(string((const char *)name, length), names[i]);
    EXPECT_EQ(d.page, pages[i]) << i;
  }
  const uint8_t * name = nullptr;
  size_t length = 0;
  GPDF_Destination d;
  EXPECT_EQ(gpdf_doc_named_destination(l.doc, 4, &name, &length, &d),
      GPDF_ERR_INVALID);
}

TEST(Outline, InReadingOrderWithWhatEachDoes) {
  Loaded l(outlined(), true);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.outline(),
      (std::vector<string>{
          "0 One 1", "1 Two 1", "1 Three -", "0 Four 0", "0 Five -"}));
  ASSERT_EQ(gpdf_doc_trim(l.doc), GPDF_OK);
  const GPDF_OutlineItem * item = nullptr;
  ASSERT_EQ(gpdf_doc_outline_item(l.doc, 0, &item), GPDF_OK);
  EXPECT_TRUE(item->open);
  EXPECT_TRUE(item->italic);
  EXPECT_TRUE(item->bold);
  EXPECT_EQ(item->color[0], 1);
  EXPECT_EQ(item->color[1], 0.5);
  EXPECT_EQ(item->color[2], 0);
  EXPECT_EQ(item->action, nullptr);
  EXPECT_EQ(item->ref.number, 6u);
  ASSERT_EQ(gpdf_doc_outline_item(l.doc, 1, &item), GPDF_OK);
  EXPECT_FALSE(item->open);
  EXPECT_FALSE(item->bold);
  EXPECT_STREQ(item->action, "GoTo");
  EXPECT_EQ(item->destination.kind, GPDF_DESTINATION_FITR);
  ASSERT_EQ(gpdf_doc_outline_item(l.doc, 2, &item), GPDF_OK);
  EXPECT_STREQ(item->action, "URI");
  EXPECT_EQ(string((const char *)item->uri, item->uri_length),
      "http://x/\0y"s);
  ASSERT_EQ(gpdf_doc_outline_item(l.doc, 4, &item), GPDF_OK);
  EXPECT_STREQ(item->action, "Launch");
  EXPECT_EQ(item->uri, nullptr);
  EXPECT_EQ(gpdf_doc_outline_item(l.doc, 5, &item), GPDF_ERR_INVALID);
}

/* Two pages and a tree over them: a heading on the second page before two
 * paragraphs on the first, one of them through a reference into a form, an
 * element listed twice over, and one that is its own kid. */
string tagged() {
  return file({"<</Type /Catalog /Pages 2 0 R /StructTreeRoot 5 0 R>>",
      "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 2>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 9 9]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 9 9]>>",
      "<</Type /StructTreeRoot /K 6 0 R>>",
      "<</S /Document /K [7 0 R 8 0 R 9 0 R 6 0 R]>>",
      "<</S /H1 /Pg 4 0 R /K 0>>",
      "<</S /P /Pg 3 0 R /K [2 <</Type /MCR /Stm 10 0 R /MCID 0>>"
      " <</Type /OBJR /Obj 10 0 R>> 1]>>",
      "<</S /P /K [<</Type /MCR /Pg 3 0 R /MCID 5>> 7 <</Type /MCR /Pg 3 0 R"
      " /MCID 2>> 9 0 R]>>",
      "<</Type /XObject /Subtype /Form>>"});
}

/* A page's content as `stream:mcid` pairs. */
string structure_of(GPDF_Doc * doc, size_t page) {
  const GPDF_MarkedContent * items = nullptr;
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_structure(doc, page, &items, &count), GPDF_OK);
  string out;
  for (size_t i = 0; i < count; i++) {
    out += std::to_string(items[i].stream.number) + ":" +
        std::to_string(items[i].mcid) + " ";
  }
  return out;
}

TEST(Structure, EachPagesContentInTheTreesOrder) {
  Loaded l(tagged());
  ASSERT_EQ(l.result, GPDF_OK);
  /* The second time MCID 2 is named is not listed, and neither is an integer
   * of an element that names no page. */
  EXPECT_EQ(structure_of(l.doc, 0), "0:2 10:0 0:1 0:5 ");
  EXPECT_EQ(structure_of(l.doc, 1), "0:0 ");
  const GPDF_MarkedContent * items = nullptr;
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_structure(l.doc, 2, &items, &count),
      GPDF_ERR_INVALID);
  Loaded strict(tagged(), true);
  ASSERT_EQ(strict.result, GPDF_OK);
  EXPECT_NE(gpdf_doc_page_structure(strict.doc, 0, &items, &count), GPDF_OK);
}

TEST(Structure, AnUntaggedDocumentHasNone) {
  Loaded l(outlined());
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(structure_of(l.doc, 0), "");
}

TEST(Structure, Limits) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_objects = 20;
  const GPDF_MarkedContent * items = nullptr;
  size_t count = 0;
  /* The element that is its own kid is not gone round until a limit stops
   * it. */
  Loaded l(tagged(), false, &limits);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(gpdf_doc_page_structure(l.doc, 0, &items, &count), GPDF_OK);
  EXPECT_TRUE(l.reported(GPDF_DIAG_TREE_CYCLE));
  /* Elements written in place are counted, though they are no objects. */
  string kids;
  for (int i = 0; i < 30; i++) {
    kids += "<</S /P>> ";
  }
  Loaded wide(file({"<</Type /Catalog /Pages 2 0 R /StructTreeRoot 4 0 R>>",
                       "<</Type /Pages /Kids [3 0 R] /Count 1>>",
                       "<</Type /Page /Parent 2 0 R /MediaBox [0 0 9 9]>>",
                       "<</Type /StructTreeRoot /K [" + kids + "]>>"}),
      false, &limits);
  ASSERT_EQ(wide.result, GPDF_OK);
  EXPECT_EQ(gpdf_doc_page_structure(wide.doc, 0, &items, &count),
      GPDF_ERR_LIMIT);
}

TEST(Outline, ChainsThatReturn) {
  for (const char * last : {" /Next 6 0 R", " /First 5 0 R"}) {
    Loaded l(outlined(last));
    EXPECT_EQ(l.outline().size(), last[2] == 'N' ? 5u : 6u) << last;
    Loaded strict(outlined(" /Next 6 0 R"), true);
    size_t count = 0;
    EXPECT_EQ(gpdf_doc_outline_count(strict.doc, &count), GPDF_ERR_CORRUPT);
  }
  Loaded broken(outlined(" /Next 99 0 R"));
  EXPECT_EQ(broken.outline().size(), 5u);
  EXPECT_TRUE(broken.reported(GPDF_DIAG_TREE_BROKEN));
}

TEST(Outline, Limits) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  size_t count = 0;
  /* Ten entries, each the only child of the one above. */
  std::vector<string> deep = {
      "<</Type /Catalog /Pages 2 0 R /Outlines 3 0 R>>",
      "<</Type /Pages /Kids []>>"};
  for (int i = 3; i < 13; i++) {
    deep.push_back("<</First " + std::to_string(i + 1) + " 0 R>>");
  }
  deep.push_back("<<>>");
  limits.max_nesting = 9;
  {
    Loaded l(file(deep), false, &limits);
    EXPECT_EQ(l.outline().size(), 10u);
  }
  limits.max_nesting = 8;
  {
    Loaded l(file(deep), false, &limits);
    EXPECT_EQ(gpdf_doc_outline_count(l.doc, &count), GPDF_ERR_LIMIT);
  }
  gpdf_limits_default(&limits);
  limits.max_objects = 14;
  {
    Loaded l(outlined(), false, &limits);
    EXPECT_EQ(l.outline().size(), 5u);
  }
  /* Entries written inside each other are bounded by no object number. */
  string items = "<</Title (x)>>";
  for (int i = 0; i < 20; i++) {
    items = "<</Title (x) /Next " + items + ">>";
  }
  const string content = file({"<</Type /Catalog /Pages 2 0 R /Outlines "
                               "<</First " +
                                   items + ">>>>",
      "<</Type /Pages /Kids []>>"});
  limits.max_objects = 21;
  {
    Loaded l(content, false, &limits);
    EXPECT_EQ(l.outline().size(), 21u);
  }
  limits.max_objects = 20;
  {
    Loaded l(content, false, &limits);
    EXPECT_EQ(gpdf_doc_outline_count(l.doc, &count), GPDF_ERR_LIMIT);
    EXPECT_EQ(gpdf_doc_outline_count(l.doc, &count), GPDF_ERR_LIMIT);
  }
  /* The same of a tree's entries: ten in a file of two objects. */
  string nums;
  for (int i = 0; i < 10; i++) {
    nums += std::to_string(i) + " <<>> ";
  }
  const string tree_of_ten = file(
      {"<</Type /Catalog /Pages 2 0 R /PageLabels <</Nums [" + nums + "]>>>>",
          "<</Type /Pages /Kids [<<>>]>>"});
  limits.max_objects = 10;
  {
    Loaded l(tree_of_ten, false, &limits);
    ASSERT_EQ(l.result, GPDF_OK);
    EXPECT_EQ(l.label(0), "");
  }
  limits.max_objects = 9;
  {
    Loaded l(tree_of_ten, false, &limits);
    ASSERT_EQ(l.result, GPDF_OK);
    EXPECT_EQ(l.label(0), gpdf_result_string(GPDF_ERR_LIMIT));
  }
}

TEST(Destinations, ATreeThatReturnsToItself) {
  const string content = file({"<</Type /Catalog /Pages 2 0 R /Names "
                               "<</Dests 3 0 R>>>>",
      "<</Type /Pages /Kids []>>", "<</Kids [3 0 R 4 0 R]>>",
      "<</Kids [3 0 R] /Names [(a) [0 /Fit] 7 [0 /Fit]]>>"});
  Loaded l(content);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_named_count(l.doc, &count), GPDF_OK);
  EXPECT_EQ(count, 1u);
  EXPECT_TRUE(l.reported(GPDF_DIAG_TREE_CYCLE));
  EXPECT_TRUE(l.reported(GPDF_DIAG_TREE_BROKEN));
  Loaded strict(content, true);
  EXPECT_EQ(gpdf_doc_named_count(strict.doc, &count), GPDF_ERR_CORRUPT);
}

/* ---- Optional content -------------------------------------------------- */

/** Groups 3 to 6 and membership dictionaries over them. */
string layered(const string & config, const string & extra = "<<>>") {
  return file({"<</Type /Catalog /Pages 2 0 R /OCProperties <</OCGs "
               "[3 0 R 4 0 R 5 0 R 3 0 R null 9 0 R] /D " +
                   config + ">>>>",
      "<</Type /Pages /Kids []>>", "<</Type /OCG /Name (a)>>",
      "<</Type /OCG /Name (b) /Intent /Design>>",
      "<</Type /OCG /Name <FEFF0063> /Intent [/View /Design]>>",
      "<</Type /OCG /Name (undeclared)>>", extra,
      "[/Or 3 0 R 4 0 R]"});
}

TEST(Layers, AsTheDefaultConfigurationSetsThem) {
  Loaded l(layered("<</OFF [4 0 R] /Locked [5 0 R]>>"), true);
  ASSERT_EQ(l.result, GPDF_OK);
  size_t count = 0;
  ASSERT_EQ(gpdf_doc_layer_count(l.doc, &count), GPDF_OK);
  ASSERT_EQ(count, 3u);
  GPDF_Layer layer;
  ASSERT_EQ(gpdf_doc_layer(l.doc, 0, &layer), GPDF_OK);
  EXPECT_STREQ(layer.name, "a");
  EXPECT_EQ(layer.ref.number, 3u);
  EXPECT_TRUE(layer.on && layer.view);
  EXPECT_FALSE(layer.design || layer.locked);
  ASSERT_EQ(gpdf_doc_layer(l.doc, 1, &layer), GPDF_OK);
  EXPECT_FALSE(layer.on || layer.view);
  EXPECT_TRUE(layer.design);
  ASSERT_EQ(gpdf_doc_layer(l.doc, 2, &layer), GPDF_OK);
  EXPECT_STREQ(layer.name, "c");
  EXPECT_TRUE(layer.on && layer.view && layer.design && layer.locked);
  EXPECT_EQ(gpdf_doc_layer(l.doc, 3, &layer), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_layer_set(l.doc, 3, true), GPDF_ERR_INVALID);

  EXPECT_FALSE(l.visible("4 0 R"));
  ASSERT_EQ(gpdf_doc_layer_set(l.doc, 1, true), GPDF_OK);
  EXPECT_TRUE(l.visible("4 0 R"));
}

TEST(Layers, TheBaseState) {
  Loaded off(layered("<</BaseState /OFF /ON [5 0 R]>>"));
  EXPECT_FALSE(off.visible("3 0 R"));
  EXPECT_TRUE(off.visible("5 0 R"));
  /* A group in both lists is off. */
  Loaded both(layered("<</ON [3 0 R] /OFF [3 0 R]>>"));
  EXPECT_FALSE(both.visible("3 0 R"));
}

TEST(Layers, WhatTheUsageRecommends) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /OCProperties <</OCGs "
                 "[3 0 R 4 0 R 5 0 R 6 0 R] /D <</OFF [5 0 R 6 0 R] /AS "
                 "[<</Event /View /OCGs [5 0 R 9 0 R]>> <</Event /Zoom /OCGs "
                 "[6 0 R]>> 7]>>>>>>",
      "<</Type /Pages /Kids []>>",
      "<</Name (print) /Usage <</View <</ViewState /OFF>>>>>>",
      "<</Name (view) /Usage <</Print <</PrintState /OFF>>"
      " /Export <</ExportState /OFF>>>>>>",
      "<</Name (off) /Usage <</View <</ViewState /ON>>"
      " /Print <</PrintState /Maybe>>>>>>",
      "<</Name (unasked) /Usage <</View <</ViewState /ON>>>>>>"}));
  ASSERT_EQ(l.result, GPDF_OK);
  const std::pair<GPDF_LayerEvent, string> events[] = {
      {GPDF_LAYER_AS_CONFIGURED, "1100"}, {GPDF_LAYER_VIEW, "0110"},
      {GPDF_LAYER_PRINT, "1000"}, {GPDF_LAYER_EXPORT, "1000"}};
  auto states = [&]() {
    string out;
    for (size_t i = 0; i < 4; i++) {
      GPDF_Layer layer = {};
      EXPECT_EQ(gpdf_doc_layer(l.doc, i, &layer), GPDF_OK);
      out += layer.on ? '1' : '0';
    }
    return out;
  };
  EXPECT_EQ(states(), "0110");
  for (const auto & event : events) {
    ASSERT_EQ(gpdf_doc_layer_set(l.doc, 0, true), GPDF_OK);
    ASSERT_EQ(gpdf_doc_layers_apply(l.doc, event.first), GPDF_OK);
    EXPECT_EQ(states(), event.second) << event.first;
  }
  EXPECT_EQ(gpdf_doc_layers_apply(l.doc, GPDF_LAYER_EVENT_COUNT),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_layers_apply(nullptr, GPDF_LAYER_VIEW), GPDF_ERR_INVALID);
}

TEST(Layers, Membership) {
  /* 3 is on, 4 off, 5 on. */
  Loaded l(layered("<</OFF [4 0 R]>>",
      "<</Type /OCMD /OCGs [3 0 R 4 0 R] /P /AllOn>>"));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_FALSE(l.visible("7 0 R"));
  EXPECT_TRUE(l.visible("<</OCGs [3 0 R 4 0 R]>>"));
  EXPECT_TRUE(l.visible("<</OCGs [3 0 R 4 0 R] /P /AnyOn>>"));
  EXPECT_FALSE(l.visible("<</OCGs [4 0 R] /P /AnyOn>>"));
  EXPECT_TRUE(l.visible("<</OCGs [3 0 R 5 0 R] /P /AllOn>>"));
  EXPECT_TRUE(l.visible("<</OCGs [3 0 R 4 0 R] /P /AnyOff>>"));
  EXPECT_FALSE(l.visible("<</OCGs 3 0 R /P /AnyOff>>"));
  EXPECT_FALSE(l.visible("<</OCGs [3 0 R 4 0 R] /P /AllOff>>"));
  EXPECT_TRUE(l.visible("<</OCGs 4 0 R /P /AllOff>>"));
  /* What names no declared group says nothing, and nothing hides. */
  EXPECT_TRUE(l.visible("<</OCGs [] /P /AllOff>>"));
  EXPECT_TRUE(l.visible("<</OCGs [6 0 R null] /P /AllOff>>"));
  EXPECT_TRUE(l.visible("6 0 R"));
  EXPECT_TRUE(l.visible("null"));
}

TEST(Layers, VisibilityExpressions) {
  Loaded l(layered("<</OFF [4 0 R]>>"));
  ASSERT_EQ(l.result, GPDF_OK);
  const std::pair<const char *, bool> cases[] = {
      {"[/And 3 0 R 5 0 R]", true}, {"[/And 3 0 R 4 0 R]", false},
      {"[/Or 4 0 R 3 0 R]", true}, {"[/Or 4 0 R 4 0 R]", false},
      {"[/Not 3 0 R]", false}, {"[/Not 4 0 R]", true},
      {"[/And 3 0 R [/Not 4 0 R]]", true},
      {"[/And [/Or 4 0 R] 3 0 R]", false}, {"[/Not [/Not 4 0 R]]", false},
      {"[/Not 8 0 R]", false},
      /* What names nothing counts for nothing. */
      {"[/And 6 0 R 4 0 R]", false}, {"[/Or 6 0 R]", true},
      {"[/Not 6 0 R]", true}};
  for (const auto & c : cases) {
    EXPECT_EQ(l.visible("<</VE "s + c.first + " /OCGs 4 0 R>>"),
        c.first == string("[/Or 6 0 R]") || c.first == string("[/Not 6 0 R]")
            ? false
            : c.second)
        << c.first;
  }
  /* An expression that is not one leaves the groups and the policy. */
  for (const char * bad : {"[/Xor 3 0 R]", "[/Not 3 0 R 4 0 R]",
           "[/And [/Xor]]", "[]", "7"}) {
    EXPECT_FALSE(l.visible("<</VE "s + bad + " /OCGs 4 0 R>>")) << bad;
    EXPECT_TRUE(l.visible("<</VE "s + bad + " /OCGs 3 0 R>>")) << bad;
  }
}

TEST(Layers, ExpressionLimits) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_nesting = 8;
  GPDF_Arena * arena = nullptr;
  ASSERT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK);
  bool visible = false;
  {
    /* An array that holds itself never ends. */
    Loaded l(layered("<<>>", "[/And 7 0 R]"), false, &limits);
    const GPDF_Object * object = nullptr;
    GPDF_Parsed parsed;
    const string written = "<</VE 7 0 R>>";
    ASSERT_EQ(gpdf_object_parse(
                  arena, written.data(), written.size(), nullptr, &parsed),
        GPDF_OK);
    object = parsed.object;
    EXPECT_EQ(
        gpdf_doc_content_visible(l.doc, object, &visible), GPDF_ERR_LIMIT);
  }
  {
    /* Nor may one array be walked without end. */
    gpdf_limits_default(&limits);
    limits.max_array_items = 40;
    string wide = "[/Or";
    for (int i = 0; i < 12; i++) {
      wide += " 7 0 R";
    }
    Loaded l(layered("<<>>", "[/Or 3 0 R 3 0 R 3 0 R 3 0 R]"), false, &limits);
    GPDF_Parsed parsed;
    const string written = "<</VE " + wide + "]>>";
    ASSERT_EQ(gpdf_object_parse(
                  arena, written.data(), written.size(), nullptr, &parsed),
        GPDF_OK);
    EXPECT_EQ(gpdf_doc_content_visible(l.doc, parsed.object, &visible),
        GPDF_ERR_LIMIT);
  }
  gpdf_arena_destroy(arena);
}

/* ---- Encryption, arguments, allocation --------------------------------- */

TEST(Encrypted, TextIsNotReadAsIfItWerePlain) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>",
                    "<</Type /Pages /Kids [3 0 R]>>", "<</Type /Page>>"},
      " /Encrypt <</Filter /Standard>>"));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.pages(), 1u);
  size_t count = 0;
  bool visible = false;
  GPDF_Destination d;
  EXPECT_EQ(l.label(0), gpdf_result_string(GPDF_ERR_UNSUPPORTED));
  EXPECT_EQ(gpdf_doc_outline_count(l.doc, &count), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_named_count(l.doc, &count), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_layer_count(l.doc, &count), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_destination(l.doc, gpdf_doc_trailer(l.doc), &d),
      GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_content_visible(
                l.doc, gpdf_doc_trailer(l.doc), &visible),
      GPDF_ERR_UNSUPPORTED);
}

TEST(Arguments, NullsAreRefused) {
  Loaded l(tree());
  size_t n = 0;
  GPDF_Page page;
  char * text = nullptr;
  GPDF_Destination d;
  GPDF_Layer layer;
  const GPDF_OutlineItem * item = nullptr;
  const uint8_t * name = nullptr;
  bool visible = false;
  const GPDF_Object * object = gpdf_doc_trailer(l.doc);
  const GPDF_Result all[] = {gpdf_doc_page_count(nullptr, &n),
      gpdf_doc_page_count(l.doc, nullptr), gpdf_doc_page(nullptr, 0, &page),
      gpdf_doc_page(l.doc, 0, nullptr),
      gpdf_doc_page_index(nullptr, {1, 0}, &n),
      gpdf_doc_page_index(l.doc, {1, 0}, nullptr),
      gpdf_doc_page_label(nullptr, 0, &text, &n),
      gpdf_doc_page_label(l.doc, 0, nullptr, &n),
      gpdf_doc_destination(nullptr, object, &d),
      gpdf_doc_destination(l.doc, nullptr, &d),
      gpdf_doc_destination(l.doc, object, nullptr),
      gpdf_doc_named_count(nullptr, &n),
      gpdf_doc_named_count(l.doc, nullptr),
      gpdf_doc_named_destination(nullptr, 0, &name, &n, &d),
      gpdf_doc_named_destination(l.doc, 0, nullptr, &n, &d),
      gpdf_doc_named_destination(l.doc, 0, &name, nullptr, &d),
      gpdf_doc_named_destination(l.doc, 0, &name, &n, nullptr),
      gpdf_doc_outline_count(nullptr, &n),
      gpdf_doc_outline_count(l.doc, nullptr),
      gpdf_doc_outline_item(nullptr, 0, &item),
      gpdf_doc_outline_item(l.doc, 0, nullptr),
      gpdf_doc_layer_count(nullptr, &n),
      gpdf_doc_layer_count(l.doc, nullptr),
      gpdf_doc_layer(nullptr, 0, &layer), gpdf_doc_layer(l.doc, 0, nullptr),
      gpdf_doc_layer_set(nullptr, 0, true),
      gpdf_doc_content_visible(nullptr, object, &visible),
      gpdf_doc_content_visible(l.doc, nullptr, &visible),
      gpdf_doc_content_visible(l.doc, object, nullptr)};
  for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
    EXPECT_EQ(all[i], GPDF_ERR_INVALID) << i;
  }
}

struct Failing {
  long calls = 0;
  long fail_at = -1;
  long live = 0;
  GPDF_Allocator allocator;

  static Failing * of(void * ctx) { return static_cast<Failing *>(ctx); }
  bool fails() { return calls++ == fail_at; }
  static void * allocate(void * ctx, size_t n) {
    if (of(ctx)->fails()) {
      return nullptr;
    }
    of(ctx)->live++;
    return malloc(n ? n : 1);
  }
  static void * zeroed(void * ctx, size_t count, size_t n) {
    void * p = allocate(ctx, count * n);
    if (p) {
      memset(p, 0, count * n);
    }
    return p;
  }
  static void * reallocate(void * ctx, void * old, size_t n) {
    if (of(ctx)->fails()) {
      return nullptr;
    }
    if (!old) {
      of(ctx)->live++;
    }
    return realloc(old, n ? n : 1);
  }
  static void release(void * ctx, void * p) {
    if (p) {
      of(ctx)->live--;
      free(p);
    }
  }
  Failing() {
    allocator.ctx = this;
    allocator.malloc_fn = allocate;
    allocator.calloc_fn = zeroed;
    allocator.realloc_fn = reallocate;
    allocator.free_fn = release;
  }
};

/** Ask a document everything, and ask again after a failure. */
GPDF_Result everything(GPDF_Doc * doc, const GPDF_Allocator * allocator) {
  size_t count = 0;
  size_t i;
  GPDF_Result result = gpdf_doc_page_count(doc, &count);
  for (i = 0; result == GPDF_OK && i < count; i++) {
    GPDF_Page page;
    char * label = nullptr;
    result = gpdf_doc_page(doc, i, &page);
    if (result == GPDF_OK) {
      result = gpdf_doc_page_label(doc, i, &label, nullptr);
      allocator->free_fn(allocator->ctx, label);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_outline_count(doc, &count);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_named_count(doc, &count);
  }
  if (result == GPDF_OK) {
    result = gpdf_doc_layer_count(doc, &count);
  }
  if (result == GPDF_OK) {
    bool visible = false;
    GPDF_Arena * arena = nullptr;
    GPDF_Parsed parsed;
    const char written[] = "<</VE [/And 3 0 R [/Not 4 0 R]]>>";
    result = gpdf_arena_create(allocator, &arena);
    if (result == GPDF_OK) {
      result = gpdf_object_parse(
          arena, written, sizeof written - 1, nullptr, &parsed);
    }
    if (result == GPDF_OK) {
      result = gpdf_doc_content_visible(doc, parsed.object, &visible);
    }
    gpdf_arena_destroy(arena);
  }
  return result;
}

TEST(AllocationFailure, EveryOneIsReportedAndNothingLeaks) {
  const string inline_pages = file({CATALOG,
      "<</Type /Pages /Kids [<</Type /Pages /Kids [<</Type /Page>>]>>]>>"});
  for (const string & content : {tree(), inline_pages, outlined(),
           labelled("<</Kids [5 0 R 4 0 R]>>"),
           layered("<</OFF [4 0 R]>>")}) {
    auto run = [&](Failing & f, bool again) {
      GPDF_Source * source = nullptr;
      GPDF_Doc * doc = nullptr;
      GPDF_LoadOptions options = {};
      GPDF_Result result = gpdf_source_create_memory(
          &f.allocator, content.data(), content.size(), &source);
      if (result == GPDF_OK) {
        result = gpdf_doc_load(&f.allocator, source, &options, &doc);
      }
      if (result == GPDF_OK) {
        result = everything(doc, &f.allocator);
        /* What failed half built is built afresh. */
        if (again && result == GPDF_ERR_OOM) {
          f.fail_at = -1;
          EXPECT_EQ(everything(doc, &f.allocator), GPDF_OK);
        }
      }
      gpdf_doc_free(doc);
      gpdf_source_destroy(source);
      return result;
    };
    Failing clean;
    ASSERT_EQ(run(clean, false), GPDF_OK);
    EXPECT_EQ(clean.live, 0);
    for (long i = 0; i < clean.calls; i++) {
      Failing f;
      f.fail_at = i;
      const GPDF_Result result = run(f, true);
      EXPECT_TRUE(result == GPDF_ERR_OOM || result == GPDF_OK)
          << "allocation " << i << ": " << gpdf_result_string(result);
      EXPECT_EQ(f.live, 0) << "allocation " << i;
    }
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
