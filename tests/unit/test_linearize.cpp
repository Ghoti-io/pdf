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
 * Linearized files: the parts in their order, the two cross-reference tables,
 * and hint tables that agree with where the objects are.
 */

#include "../files.hpp"

#include <gtest/gtest.h>

#include <map>

using namespace files;

namespace {

GPDF_SaveOptions linear() {
  GPDF_SaveOptions options = {};
  options.linearize = true;
  return options;
}

string save(Loaded & l, GPDF_SaveOptions options = linear()) {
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

uint64_t after(const string & out, const string & key, size_t from = 0) {
  const size_t at = out.find(key, from);
  EXPECT_NE(at, string::npos) << key;
  return at == string::npos ? 0 : strtoull(&out[at + key.size()], nullptr, 10);
}

/** What a linearized file says of itself, and its objects. */
struct Parsed {
  string out;
  uint64_t length, hint_at, hint_length, first_page, end_of_first, pages, main;
  std::map<uint32_t, size_t> at;   /* From both tables. */
  std::map<uint32_t, size_t> size; /* `n 0 obj` to the end of `endobj`. */

  explicit Parsed(const string & file) : out(file) {
    length = after(out, "/L ");
    hint_at = after(out, "/H [");
    char * end = nullptr;
    strtoull(&out[out.find("/H [") + 4], &end, 10);
    hint_length = strtoull(end, nullptr, 10);
    first_page = after(out, "/O ");
    end_of_first = after(out, "/E ");
    pages = after(out, "/N ");
    main = after(out, "/T ");
    table(out.find("\nxref\n") + 1);
    table(after(out, "/Prev "));
    for (auto & [number, offset] : at) {
      EXPECT_EQ(out.compare(offset, std::to_string(number).size() + 6,
                    std::to_string(number) + " 0 obj"),
          0)
          << number;
      size[number] = out.find("endobj\n", offset) + 7 - offset;
    }
  }

  void table(size_t from) {
    ASSERT_EQ(out.compare(from, 5, "xref\n"), 0);
    char * end = nullptr;
    const unsigned long start = strtoul(&out[from + 5], &end, 10);
    const unsigned long count = strtoul(end, &end, 10);
    const size_t entries = static_cast<size_t>(end - out.data()) + 1;
    for (unsigned long i = 0; i < count; i++) {
      const size_t line = entries + 20 * i;
      if (out[line + 17] == 'n') {
        at[static_cast<uint32_t>(start + i)] =
            strtoull(&out[line], nullptr, 10);
      }
    }
  }

  string object(uint32_t number) const {
    return out.substr(at.at(number), size.at(number));
  }

  /* Where a hint's offset really is (F.4). */
  uint64_t real(uint64_t offset) const {
    return offset >= hint_at ? offset + hint_length : offset;
  }
};

struct Bits {
  const uint8_t * data;
  size_t at = 0;
  uint64_t get(unsigned width) {
    uint64_t value = 0;
    while (width--) {
      value = (value << 1) | ((data[at / 8] >> (7 - at % 8)) & 1u);
      at++;
    }
    return value;
  }
  void align() {
    at = (at + 7) / 8 * 8;
  }
  std::vector<uint64_t> column(size_t count, unsigned width) {
    std::vector<uint64_t> values;
    for (size_t i = 0; i < count; i++) {
      values.push_back(get(width));
    }
    align();
    return values;
  }
};

/** Three pages: a font all of them use, something two later ones use, things
 * one uses, outlines, a thumbnail, and a reference to `null`. */
string book(const string & mode = " /PageMode /UseOutlines") {
  return file(
      {"<</Type /Catalog /Pages 2 0 R /Outlines 12 0 R" + mode +
              " /ViewerPreferences 15 0 R>>",
          "<</Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3"
          " /MediaBox [0 0 10 10] /Resources 6 0 R>>",
          "<</Type /Page /Parent 2 0 R /Contents 7 0 R /Thumb 16 0 R>>",
          "<</Type /Page /Parent 2 0 R /Contents 8 0 R /X 10 0 R>>",
          "<</Type /Page /Parent 2 0 R /Contents 9 0 R /X 10 0 R /Y 11 0 R"
          " /Z 17 0 R>>",
          "<</Font <</F 18 0 R>>>>", stream("", "(first)"),
          stream("", "(second page)"), stream("", "(third)"), "(shared)",
          "(private)", "<</Type /Outlines /First 13 0 R /Count 1>>",
          "<</Title (t) /Parent 12 0 R /Dest [3 0 R /Fit]>>",
          "<</Title (info)>>", "<</HideToolbar true>>",
          stream("", "thumb"), "null",
          "<</Type /Font /Subtype /Type1 /BaseFont /Courier>>"},
      " /Info 14 0 R");
}

struct Hints {
  uint64_t least_objects, location;
  std::vector<uint64_t> objects, length, shared, content_at, content_length;
  std::vector<uint64_t> ids;
  uint64_t first_shared, first_shared_at, first_page_entries, total;
  std::vector<uint64_t> groups;
  uint64_t outline[4] = {0, 0, 0, 0};
};

Hints hints(const Parsed & p) {
  Hints h;
  const string object = p.out.substr(p.hint_at, p.hint_length);
  EXPECT_EQ(object.substr(object.size() - 7), "endobj\n");
  const size_t data = object.find("stream\n") + 7;
  const size_t shared_at = after(object, "/S ");
  Bits b{reinterpret_cast<const uint8_t *>(object.data()) + data};
  h.least_objects = b.get(32);
  h.location = b.get(32);
  const unsigned objects_width = static_cast<unsigned>(b.get(16));
  const uint64_t least_length = b.get(32);
  const unsigned length_width = static_cast<unsigned>(b.get(16));
  const uint64_t least_at = b.get(32);
  const unsigned at_width = static_cast<unsigned>(b.get(16));
  const uint64_t least_content = b.get(32);
  const unsigned content_width = static_cast<unsigned>(b.get(16));
  const unsigned shared_width = static_cast<unsigned>(b.get(16));
  const unsigned id_width = static_cast<unsigned>(b.get(16));
  EXPECT_EQ(b.get(16), 0u);
  EXPECT_EQ(b.get(16), 1u);
  const size_t n = p.pages;
  h.objects = b.column(n, objects_width);
  h.length = b.column(n, length_width);
  h.shared = b.column(n, shared_width);
  size_t ids = 0;
  for (size_t i = 0; i < n; i++) {
    h.objects[i] += h.least_objects;
    h.length[i] += least_length;
    ids += h.shared[i];
  }
  h.ids = b.column(ids, id_width);
  h.content_at = b.column(n, at_width);
  h.content_length = b.column(n, content_width);
  for (size_t i = 0; i < n; i++) {
    h.content_at[i] += least_at;
    h.content_length[i] += least_content;
  }
  EXPECT_EQ(b.at, shared_at * 8);

  h.first_shared = b.get(32);
  h.first_shared_at = b.get(32);
  h.first_page_entries = b.get(32);
  h.total = b.get(32);
  EXPECT_EQ(b.get(16), 0u);
  const uint64_t least_group = b.get(32);
  const unsigned group_width = static_cast<unsigned>(b.get(16));
  h.groups = b.column(h.total, group_width);
  for (uint64_t & group : h.groups) {
    group += least_group;
  }
  for (uint64_t signed_ : b.column(h.total, 1)) {
    EXPECT_EQ(signed_, 0u);
  }
  if (object.find("/O ") < data) {
    EXPECT_EQ(b.at, after(object, "/O ") * 8);
    for (uint64_t & value : h.outline) {
      value = b.get(32);
    }
  }
  return h;
}

/* The bytes of `count` objects from `first`. */
uint64_t span(const Parsed & p, uint64_t first, uint64_t count) {
  uint64_t total = 0;
  for (uint64_t i = 0; i < count; i++) {
    total += p.size.at(static_cast<uint32_t>(first + i));
  }
  return total;
}

TEST(Linearize, ThePartsAndTheHintsAgree) {
  Loaded l(book());
  ASSERT_EQ(l.result, GPDF_OK);
  const Parsed p(save(l));
  EXPECT_EQ(p.length, p.out.size());
  EXPECT_EQ(p.pages, 3u);
  ASSERT_EQ(p.out.compare(0, 9, "%PDF-1.7\n"), 0);
  /* The parameter dictionary is the first object. */
  EXPECT_LT(p.out.find("/Linearized 1"), 40u);
  /* `/T` is the white space before the main table's first entry. */
  EXPECT_EQ(p.out.compare(p.main, 12, "\n0000000000 "), 0);
  EXPECT_EQ(p.out.compare(after(p.out, "startxref\n", p.main), 4, "xref"), 0);

  const Hints h = hints(p);
  const uint32_t page = static_cast<uint32_t>(p.first_page);
  EXPECT_NE(p.object(page).find("/Type /Page "), string::npos);
  EXPECT_EQ(p.real(h.location), p.at.at(page));
  EXPECT_EQ(p.at.at(page), p.hint_at + p.hint_length);

  /* Part 6: the page, its contents, resources and font, and the outlines. */
  EXPECT_EQ(h.first_page_entries, 6u);
  EXPECT_EQ(h.objects[0], 6u);
  EXPECT_EQ(h.length[0], span(p, page, 6));
  EXPECT_EQ(p.end_of_first, p.at.at(page) + h.length[0]);
  EXPECT_NE(p.object(page + 4).find("/Type /Outlines"), string::npos);
  EXPECT_EQ(h.outline[0], page + 4u);
  EXPECT_EQ(p.real(h.outline[1]), p.at.at(page + 4));
  EXPECT_EQ(h.outline[2], 2u);
  EXPECT_EQ(h.outline[3], span(p, page + 4, 2));

  /* Part 7: each later page's own, numbered from 1. */
  EXPECT_EQ(h.objects[1], 2u);
  EXPECT_EQ(h.objects[2], 3u);
  EXPECT_NE(p.object(1).find("/Type /Page "), string::npos);
  EXPECT_NE(p.object(3).find("/Type /Page "), string::npos);
  EXPECT_EQ(h.length[1], span(p, 1, 2));
  EXPECT_EQ(h.length[2], span(p, 3, 3));
  EXPECT_EQ(p.at.at(1), p.end_of_first);
  for (size_t i = 0; i < 3; i++) {
    const uint64_t from = i == 0 ? page : i == 1 ? 1 : 3;
    EXPECT_EQ(h.content_at[i], p.size.at(static_cast<uint32_t>(from)));
    EXPECT_EQ(h.content_length[i],
        p.size.at(static_cast<uint32_t>(from + 1)));
  }

  /* Part 8, and which of parts 6 and 8 each later page uses. */
  EXPECT_EQ(h.total, 7u);
  EXPECT_EQ(h.first_shared, 6u);
  EXPECT_EQ(p.object(6).find("(shared)") != string::npos, true);
  EXPECT_EQ(p.real(h.first_shared_at), p.at.at(6));
  for (uint64_t i = 0; i < 6; i++) {
    EXPECT_EQ(h.groups[i], p.size.at(static_cast<uint32_t>(page + i))) << i;
  }
  EXPECT_EQ(h.groups[6], p.size.at(6));
  EXPECT_EQ(h.shared, (std::vector<uint64_t>{0, 3, 3}));
  EXPECT_EQ(h.ids, (std::vector<uint64_t>{6, 2, 3, 6, 2, 3}));

  /* The `null` is written as that, and numbers nothing. */
  EXPECT_NE(p.object(3).find("/Z null"), string::npos);
  /* Inherited entries are on the pages and off the tree. */
  EXPECT_NE(p.object(1).find("/MediaBox"), string::npos);
  for (auto & [number, offset] : p.at) {
    if (p.object(number).find("/Type /Pages") != string::npos) {
      EXPECT_EQ(p.object(number).find("/MediaBox"), string::npos);
    }
  }

  Loaded again(p.out);
  ASSERT_EQ(again.result, GPDF_OK);
  EXPECT_EQ(gpdf_diagnostics_count(gpdf_doc_diagnostics(again.doc)), 0u);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(again.doc, &count), GPDF_OK);
  EXPECT_EQ(count, 3u);
  /* Linearized again, it is the same file. */
  EXPECT_EQ(save(again), p.out);
}

TEST(Linearize, OutlinesNotShownComeLast) {
  Loaded l(book(""));
  const Parsed p(save(l));
  const Hints h = hints(p);
  EXPECT_EQ(h.objects[0], 4u);
  EXPECT_GT(p.at.at(static_cast<uint32_t>(h.outline[0])), p.end_of_first);
  EXPECT_EQ(p.real(h.outline[1]),
      p.at.at(static_cast<uint32_t>(h.outline[0])));
  EXPECT_EQ(h.outline[2], 2u);
}

TEST(Linearize, OutlinesAreOrderedAsShownClosedOnesLast) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /Outlines 4 0 R>>", PAGES,
      PAGE, "<</First 5 0 R>>",
      "<</Title (a) /First 7 0 R /Count -1 /Next 6 0 R>>",
      "<</Title (b) /A 8 0 R>>", "<</Title (under a)>>",
      "<</S /GoTo /D [3 0 R /Fit]>>"}));
  const string out = save(l);
  const size_t a = out.find("(a)");
  const size_t b = out.find("(b)");
  const size_t under = out.find("(under a)");
  const size_t action = out.find("/GoTo");
  ASSERT_NE(action, string::npos);
  EXPECT_LT(a, b);
  EXPECT_LT(b, under);
  EXPECT_LT(under, action);
}

TEST(Linearize, AFormAndAnOpenActionAreForOpening) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /OpenAction 4 0 R"
                 " /AcroForm <</Fields [5 0 R]>> /Threads 6 0 R>>",
      PAGES, PAGE, "<</S /JavaScript /JS (x)>>", "<</T (field)>>",
      "[7 0 R]", "<</I <</Title (thread)>>>>"}));
  const Parsed p(save(l));
  for (const char * needed : {"/JavaScript", "(field)", "(thread)"}) {
    EXPECT_LT(p.out.find(needed), p.hint_at) << needed;
  }
}

TEST(Linearize, ImagesAndFontProgramsComeAfterAPagesOtherObjects) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES,
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1] /A 4 0 R /B 5 0 R"
      " /C 6 0 R /D 7 0 R>>",
      stream("/Length1 1", "program"), stream("/Subtype /Image", "picture"),
      stream("/Subtype /Type1C", "compact"), "(plain)"}));
  const string out = save(l);
  EXPECT_LT(out.find("(plain)"), out.find("picture"));
  EXPECT_LT(out.find("picture"), out.find("program"));
  EXPECT_LT(out.find("picture"), out.find("compact"));
}

TEST(Linearize, WhatOnlyAThumbnailUsesIsNotThePages) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES,
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1] /Thumb 4 0 R>>",
      stream("/ColorSpace 5 0 R", "t"), "/DeviceGray"}));
  const Parsed p(save(l));
  EXPECT_EQ(hints(p).objects[0], 1u);
}

TEST(Linearize, ALaterPagesObjectUsedElsewhereIsNotItsOwn) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /Other 5 0 R>>",
      "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 2>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1]>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1] /A 5 0 R>>",
      "(also elsewhere)"}));
  const Parsed p(save(l));
  EXPECT_EQ(hints(p).objects[1], 1u);
}

TEST(Linearize, APageOutsideTheTreeAndTheCatalogAreNotWalkedInto) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES,
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1] /Stray 4 0 R"
      " /Back 1 0 R>>",
      "<</Type /Page /Contents 5 0 R>>", stream("", "stray")}));
  const Parsed p(save(l));
  EXPECT_EQ(hints(p).objects[0], 1u);
}

TEST(Linearize, WhatOnlyTheTreeNamedIsDropped) {
  /* The only page has its own resources, so the tree's are nobody's. */
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Kids [3 0 R] /Count 1 /Resources 4 0 R>>",
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1] /Resources <<>>>>",
      "(nobody's)"}));
  const string out = save(l);
  EXPECT_EQ(out.find("nobody"), string::npos);
  Loaded again(out);
  EXPECT_EQ(save(again), out);
}

TEST(Linearize, IsEncryptedAsAsked) {
  unsigned next = 1;
  const auto counting = [](void * c, void * out, size_t n) {
    unsigned * state = static_cast<unsigned *>(c);
    for (size_t i = 0; i < n; i++) {
      static_cast<uint8_t *>(out)[i] = static_cast<uint8_t>((*state)++);
    }
    return GPDF_OK;
  };
  GPDF_EncryptOptions e = {};
  e.user_password = "pw";
  e.user_password_length = 2;
  GPDF_SaveOptions options = linear();
  options.encryption = GPDF_ENCRYPTION_SET;
  options.encrypt = &e;
  options.random = counting;
  options.random_context = &next;
  Loaded l(book());
  const Parsed p(save(l, options));
  EXPECT_EQ(p.length, p.out.size());
  EXPECT_EQ(p.out.find("(shared)"), string::npos);

  Loaded again(p.out);
  ASSERT_EQ(again.result, GPDF_OK);
  EXPECT_TRUE(gpdf_doc_is_encrypted(again.doc));
  ASSERT_EQ(gpdf_doc_authenticate(again.doc, "pw", 2), GPDF_OK);
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_page_count(again.doc, &count), GPDF_OK);
  EXPECT_EQ(count, 3u);
  /* And once more, keeping the encryption it has. */
  EXPECT_NE(save(again).substr(0, 1), "<");
}

TEST(Linearize, ARepeatedKeyDrawsNoVector) {
  const auto counting = [](void * c, void * out, size_t n) {
    unsigned * state = static_cast<unsigned *>(c);
    for (size_t i = 0; i < n; i++) {
      static_cast<uint8_t *>(out)[i] = static_cast<uint8_t>((*state)++);
    }
    return GPDF_OK;
  };
  GPDF_EncryptOptions e = {};
  e.user_password = "pw";
  e.user_password_length = 2;
  string written[2];
  for (int repeated = 0; repeated < 2; repeated++) {
    unsigned next = 1;
    GPDF_SaveOptions options = {};
    options.mode = GPDF_SAVE_REWRITE;
    options.encryption = GPDF_ENCRYPTION_SET;
    /* In an object stream the whole is enciphered, not each string. */
    options.structure = GPDF_STRUCTURE_TABLE;
    options.encrypt = &e;
    options.random = counting;
    options.random_context = &next;
    Loaded l(file({"<</Type /Catalog /Pages 2 0 R /A 4 0 R>>", PAGES, PAGE,
        repeated ? "<</K (gone) /K (kept) /L (after)>>"
                 : "<</K (kept) /L (after)>>"}));
    written[repeated] = save(l, options);
    ASSERT_NE(written[repeated].substr(0, 1), "<");
  }
  EXPECT_EQ(written[0], written[1]);
}

void expect_refused(const string & source) {
  SCOPED_TRACE(source);
  Loaded l(source);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(save(l), "<" + string(gpdf_result_string(GPDF_ERR_UNSUPPORTED)) +
          ">");
  EXPECT_TRUE(l.reported(GPDF_DIAG_SAVE_LINEARIZE));
}

TEST(Linearize, APageWrittenInsideItsParentGoesByImporting) {
  const string source = file({"<</Type /Catalog /Pages 2 0 R>>",
      "<</Type /Pages /Count 1 /Kids [<</Type /Page /Parent 2 0 R"
      " /MediaBox [0 0 10 10]>>]>>"});
  expect_refused(source);
  Loaded l(source);
  GPDF_Doc * made = nullptr;
  ASSERT_EQ(gpdf_doc_create(nullptr, &made), GPDF_OK);
  EXPECT_EQ(gpdf_doc_import_pages(made, 0, l.doc, nullptr, 0, nullptr),
      GPDF_OK);
  string out;
  const GPDF_SaveOptions options = linear();
  EXPECT_EQ(gpdf_doc_save(made, &options,
                [](void * c, const void * data, size_t size) {
                  static_cast<string *>(c)->append(
                      static_cast<const char *>(data), size);
                  return GPDF_OK;
                },
                &out),
      GPDF_OK);
  EXPECT_TRUE(holds(out, "/Linearized 1"));
  gpdf_doc_free(made);
}

TEST(Linearize, Refusals) {
  const string catalog = "<</Type /Catalog /Pages 2 0 R>>";
  /* No page. */
  expect_refused(file({catalog, "<</Type /Pages /Kids [] /Count 0>>"}));
  /* A page that is no object of its own. */
  expect_refused(file({catalog,
      "<</Type /Pages /Kids [<</Type /Page /MediaBox [0 0 1 1]>>]"
      " /Count 1>>"}));
  /* One page twice. */
  expect_refused(file({catalog,
      "<</Type /Pages /Kids [3 0 R 3 0 R] /Count 2>>", PAGE}));
  /* A tree that returns to itself. */
  expect_refused(file({catalog,
      "<</Type /Pages /Kids [4 0 R 3 0 R] /Count 2>>",
      "<</Type /Pages /Kids [2 0 R] /Count 1>>", PAGE}));
  /* A page where the tree belongs. */
  expect_refused(file({"<</Type /Catalog /Pages 3 0 R>>", PAGES, PAGE}));
  /* A tree whose `/Kids`, named by reference, holds what is no node. */
  expect_refused(file({catalog, "<</Type /Pages /Kids 4 0 R /Count 1>>", PAGE,
      "[3 0 R 7]"}));

  Loaded l(book());
  GPDF_SaveOptions options = linear();
  const string invalid =
      "<" + string(gpdf_result_string(GPDF_ERR_INVALID)) + ">";
  options.mode = GPDF_SAVE_APPEND;
  EXPECT_EQ(save(l, options), invalid);
  options = linear();
  options.structure = GPDF_STRUCTURE_STREAMS;
  EXPECT_EQ(save(l, options), invalid);
}

TEST(Linearize, ASignedFileIsNotAppendedToInItsPlace) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /F 4 0 R>>", PAGES, PAGE,
      "<</Type /Sig /ByteRange [0 1 2 3] /Contents <00>>>"}));
  EXPECT_EQ(save(l),
      "<" + string(gpdf_result_string(GPDF_ERR_UNSUPPORTED)) + ">");
  EXPECT_TRUE(l.reported(GPDF_DIAG_SIGNED));
  GPDF_SaveOptions options = linear();
  options.break_signatures = true;
  EXPECT_NE(save(l, options).substr(0, 1), "<");
}

TEST(Linearize, PagesThatShareMuchReachALimit) {
  const size_t pages = 1100;
  const size_t shared = 1000;
  std::vector<string> objects = {"<</Type /Catalog /Pages 2 0 R>>", "", ""};
  string kids;
  string all = "[";
  for (size_t i = 0; i < shared; i++) {
    objects.push_back("(s)");
    all += std::to_string(objects.size()) + " 0 R ";
  }
  objects[2] = all + "]";
  for (size_t i = 0; i < pages; i++) {
    objects.push_back(
        "<</Type /Page /Parent 2 0 R /MediaBox [0 0 1 1] /S 3 0 R>>");
    kids += std::to_string(objects.size()) + " 0 R ";
  }
  objects[1] = "<</Type /Pages /Kids [" + kids + "] /Count " +
      std::to_string(pages) + ">>";
  Loaded l(file(objects));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(
      save(l), "<" + string(gpdf_result_string(GPDF_ERR_LIMIT)) + ">");
}

TEST(Linearize, EveryAllocationMayFail) {
  for (size_t left = 0;; left++) {
    Failing f;
    bool done = false;
    {
      Loaded l(book(), &f.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      f.left = left;
      uint8_t * data = nullptr;
      size_t length = 0;
      GPDF_SaveOptions options = linear();
      GPDF_Result r =
          gpdf_doc_save_to_memory(l.doc, &options, &data, &length);
      if (r == GPDF_OK) {
        done = !f.failed;
        f.allocator.free_fn(f.allocator.ctx, data);
      }
      else {
        EXPECT_EQ(r, GPDF_ERR_OOM) << left;
      }
      f.left = SIZE_MAX;
    }
    ASSERT_EQ(f.live, 0u) << left;
    if (done) {
      break;
    }
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
