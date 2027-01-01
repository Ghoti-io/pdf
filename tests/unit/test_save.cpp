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
 * Writing a document out in full, and the filters written.
 */

#include "../../tools/rewrite/same.h"
#include "../failing.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <string>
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
};

/** The file written for a document, or the result's name in angle brackets. */
string saved(Loaded & l, const GPDF_SaveOptions * options = nullptr) {
  uint8_t * data = nullptr;
  size_t length = 0;
  GPDF_Result r = gpdf_doc_save_to_memory(l.doc, options, &data, &length);
  if (r != GPDF_OK) {
    return "<" + string(gpdf_result_string(r)) + ">";
  }
  string out(reinterpret_cast<char *>(data), length);
  free(data);
  return out;
}

string refused(GPDF_Result r) {
  return "<" + string(gpdf_result_string(r)) + ">";
}

GPDF_SaveOptions with(GPDF_Structure structure, bool compress = false) {
  GPDF_SaveOptions options = {};
  options.structure = structure;
  options.compress_streams = compress;
  return options;
}

const string CATALOG = "<</Type /Catalog /Pages 2 0 R>>";
const string PAGES = "<</Type /Pages /Kids [] /Count 0>>";

string stream(const string & data, const string & entries = "") {
  return "<<" + entries + "/Length " + std::to_string(data.size()) +
      ">>\nstream\n" + data + "\nendstream";
}

/** Objects of every kind, out of order, with some that nothing reaches. */
string everything() {
  return file(
      {"<</Type /Catalog /Pages 5 0 R /A 3 0 R /Gone 99 0 R /Old 5 7 R"
          " /Empty 9 0 R>>",
          "(nothing reaches this)",
          "<</S (a \\(b\\) \\\\ \\r\\n) /B <00FF0D0A41> /N /a#20b#23"
          " /R [1 -2.5 0.0000001 100000000000000000000.0 true false null]"
          " /Deep [[<</X 4 0 R>>]] /Self 3 0 R>>",
          stream("raw\rdata\nendstream inside", "/Extra 6 0 R "),
          PAGES, "7 0 R", "(at the end of a chain)", "<</Title (info)>>",
          "99 0 R"},
      " /Info 8 0 R /ID [<414243> <444546>] /DocChecksum /ABC");
}

/** Load, save, and check what a rewrite promises. */
void kept(const string & source, const GPDF_SaveOptions & options,
    const char * label) {
  SCOPED_TRACE(label);
  Loaded a(source);
  ASSERT_EQ(a.result, GPDF_OK);
  const string once = saved(a, &options);
  ASSERT_NE(once.substr(0, 1), "<") << once;

  Loaded b(once, true);
  ASSERT_EQ(b.result, GPDF_OK);
  uint32_t at = 0;
  Loaded again(source);
  const char * why = gpdf_same_graph(again.doc, b.doc, &at);
  EXPECT_EQ(why, nullptr) << why << " at " << at;
  EXPECT_EQ(gpdf_diagnostics_count(gpdf_doc_diagnostics(b.doc)), 0u);

  /* The same document again, and what was written, give the same bytes. */
  EXPECT_EQ(saved(a, &options), once);
  Loaded c(once, true);
  EXPECT_EQ(saved(c, &options), once);
}

/* ---- The full rewrite --------------------------------------------------- */

TEST(Save, TheCompressionLevelIsTaken) {
  /* Words in an order that repeats late, which more searching packs tighter. */
  string data;
  uint32_t x = 1;
  const char * words[] = {"page ", "font ", "stream ", "object ", "the ", "of "};
  for (int i = 0; i < 8000; i++) {
    x = x * 1103515245u + 12345u;
    data += words[(x >> 16) % 6];
  }
  const string source = file({"<</Type /Catalog /Pages 2 0 R /A 3 0 R>>",
      PAGES, stream(data)});
  Loaded l(source);
  for (GPDF_Structure structure :
      {GPDF_STRUCTURE_TABLE, GPDF_STRUCTURE_STREAMS}) {
    GPDF_SaveOptions options = with(structure, true);
    const string usual = saved(l, &options);
    options.compression_level = 6;
    EXPECT_EQ(saved(l, &options), usual);
    options.compression_level = 1;
    const string quick = saved(l, &options);
    EXPECT_GT(quick.size(), usual.size() + 50);
    options.compression_level = 9;
    EXPECT_LE(saved(l, &options).size(), usual.size());
    Loaded back(quick, true);
    EXPECT_EQ(back.result, GPDF_OK);
    for (int bad : {-1, 10}) {
      options.compression_level = bad;
      EXPECT_EQ(saved(l, &options), refused(GPDF_ERR_INVALID)) << bad;
    }
  }
}

TEST(Save, KeepsTheGraphInEveryForm) {
  for (GPDF_Structure structure :
      {GPDF_STRUCTURE_AUTO, GPDF_STRUCTURE_TABLE, GPDF_STRUCTURE_STREAMS}) {
    for (bool compress : {false, true}) {
      kept(everything(), with(structure, compress),
          std::to_string(structure).c_str());
    }
  }
}

TEST(Save, OnlyTheLastOfARepeatedKeyIsWritten) {
  const string source = file({"<</K (zeroth) /Type /Catalog /Pages 2 0 R /K (first)"
                              " /K (last) /S 3 0 R>>",
      PAGES, stream("data", "/F (one) /F null /N 1 /N 2 ")});
  for (bool compress : {false, true}) {
    Loaded l(source);
    ASSERT_EQ(l.result, GPDF_OK);
    const GPDF_SaveOptions options = with(GPDF_STRUCTURE_TABLE, compress);
    const string out = saved(l, &options);
    EXPECT_NE(out.find("<</Type /Catalog"), string::npos) << out;
    EXPECT_NE(out.find("(last)"), string::npos) << out;
    EXPECT_EQ(out.find("(first)"), string::npos) << out;
    EXPECT_EQ(out.find("(one)"), string::npos) << out;
    EXPECT_NE(out.find("/F null"), string::npos) << out;
    EXPECT_NE(out.find("/N 2"), string::npos) << out;
    EXPECT_EQ(out.find("/N 1"), string::npos) << out;
  }
  /* The dump of an object shows it as written. */
  Loaded l(source);
  const GPDF_Object * object = nullptr;
  ASSERT_EQ(gpdf_doc_resolve(l.doc, {1, 0}, &object), GPDF_OK);
  char * text = nullptr;
  size_t length = 0;
  ASSERT_EQ(gpdf_object_dump(nullptr, object, &text, &length), GPDF_OK);
  EXPECT_NE(string(text, length).find("(first)"), string::npos);
  gpdf_allocator_default()->free_fn(gpdf_allocator_default()->ctx, text);
  kept(source, with(GPDF_STRUCTURE_AUTO, false), "repeated");
}

TEST(Save, NumbersWhatIsReachedAndWritesNothingElse) {
  Loaded l(everything());
  const GPDF_SaveOptions table = with(GPDF_STRUCTURE_TABLE);
  const string out = saved(l, &table);
  EXPECT_EQ(out.substr(0, 15), "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n");
  /* Breadth first: the catalog, the information, then what the catalog names
   * in its order.  A reference to nothing is `null`, and so is an object that
   * is only such a reference. */
  EXPECT_NE(out.find("1 0 obj\n<</Type /Catalog /Pages 3 0 R /A 4 0 R"
                     " /Gone null /Old null /Empty 5 0 R>>\nendobj\n"),
      string::npos)
      << out;
  EXPECT_NE(out.find("2 0 obj\n<</Title (info)>>"), string::npos);
  EXPECT_NE(out.find("3 0 obj\n" + PAGES), string::npos);
  EXPECT_NE(out.find("5 0 obj\nnull\nendobj"), string::npos) << out;
  EXPECT_NE(out.find("/Self 4 0 R"), string::npos);
  EXPECT_EQ(out.find("nothing reaches"), string::npos);
  EXPECT_EQ(out.find("DocChecksum"), string::npos);
  /* Binary strings in hexadecimal, others as text. */
  EXPECT_NE(out.find("/B <00FF0D0A41>"), string::npos);
  EXPECT_NE(out.find("/S (a \\(b\\) \\\\ \\015\\012)"), string::npos) << out;
  EXPECT_NE(out.find("/ID [(ABC)"), string::npos);
  EXPECT_NE(out.find("xref\n0 9\n0000000000 65535 f \n0000000015 00000 n \n"),
      string::npos)
      << out;
  EXPECT_NE(out.find("trailer\n<</Size 9/Root 1 0 R/Info 2 0 R/ID ["), string::npos)
      << out;
}

TEST(Save, WhatIsOnlyAReferenceStaysOutOfObjectStreams) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /A 3 0 R /B 4 0 R>>", PAGES,
      "4 0 R", "(there)"}));
  const GPDF_SaveOptions streams = with(GPDF_STRUCTURE_STREAMS);
  const string out = saved(l, &streams);
  Loaded back(out, true);
  ASSERT_EQ(back.result, GPDF_OK);
  GPDF_Entry entry;
  ASSERT_EQ(gpdf_doc_entry(back.doc, 3, &entry), GPDF_OK);
  EXPECT_EQ(entry.kind, GPDF_ENTRY_OFFSET);
  ASSERT_EQ(gpdf_doc_entry(back.doc, 4, &entry), GPDF_OK);
  EXPECT_EQ(entry.kind, GPDF_ENTRY_COMPRESSED);
}

TEST(Save, TheVersionChoosesTheForm) {
  const auto file_of = [](const string & header, const string & catalog) {
    string f = file({catalog, PAGES});
    f.replace(0, 8, header);
    return f;
  };
  struct {
    const char * header;
    const char * catalog_version;
    GPDF_Structure structure;
    const char * written;
    bool streams;
  } const cases[] = {
      {"%PDF-1.4", "", GPDF_STRUCTURE_AUTO, "%PDF-1.4", false},
      {"%PDF-1.5", "", GPDF_STRUCTURE_AUTO, "%PDF-1.5", true},
      {"%PDF-1.4", "/Version /1.6", GPDF_STRUCTURE_AUTO, "%PDF-1.6", true},
      {"%PDF-1.6", "/Version /1.4", GPDF_STRUCTURE_AUTO, "%PDF-1.6", true},
      {"%PDF-1.4", "/Version /x.y", GPDF_STRUCTURE_AUTO, "%PDF-1.4", false},
      {"%PDF-1.4", "", GPDF_STRUCTURE_STREAMS, "%PDF-1.5", true},
      {"%PDF-2.0", "", GPDF_STRUCTURE_TABLE, "%PDF-2.0", false},
  };
  for (const auto & c : cases) {
    SCOPED_TRACE(string(c.header) + c.catalog_version);
    Loaded l(file_of(c.header,
        "<</Type /Catalog /Pages 2 0 R " + string(c.catalog_version) + ">>"));
    const GPDF_SaveOptions options = with(c.structure);
    const string out = saved(l, &options);
    EXPECT_EQ(out.substr(0, 8), c.written);
    EXPECT_EQ(out.find("/ObjStm") != string::npos, c.streams);
    EXPECT_EQ(out.find("/XRef") != string::npos, c.streams);
    EXPECT_EQ(out.find("\nxref\n") != string::npos, !c.streams);
    Loaded back(out, true);
    EXPECT_EQ(back.result, GPDF_OK);
  }
}

TEST(Save, ObjectStreamsHoldAHundred) {
  std::vector<string> objects = {"<</Type /Catalog /Pages 2 0 R /All 3 0 R>>",
      PAGES, ""};
  string all = "[";
  for (int i = 4; i <= 250; i++) {
    all += std::to_string(i) + " 0 R ";
    objects.push_back("<</I " + std::to_string(i) + ">>");
  }
  objects[2] = all + "4 0 R]";
  const string source = file(objects);
  Loaded l(source);
  const string out = saved(l);
  Loaded back(out, true);
  ASSERT_EQ(back.result, GPDF_OK);
  GPDF_Entry entry;
  ASSERT_EQ(gpdf_doc_entry(back.doc, 100, &entry), GPDF_OK);
  EXPECT_EQ(entry.kind, GPDF_ENTRY_COMPRESSED);
  EXPECT_EQ(entry.stream, 251u);
  EXPECT_EQ(entry.index, 99u);
  ASSERT_EQ(gpdf_doc_entry(back.doc, 101, &entry), GPDF_OK);
  EXPECT_EQ(entry.stream, 252u);
  EXPECT_EQ(entry.index, 0u);
  ASSERT_EQ(gpdf_doc_entry(back.doc, 250, &entry), GPDF_OK);
  EXPECT_EQ(entry.stream, 253u);
  EXPECT_EQ(entry.index, 49u);
  /* Three object streams and the cross-reference stream. */
  EXPECT_EQ(gpdf_doc_object_limit(back.doc), 255u);
  kept(source, with(GPDF_STRUCTURE_STREAMS), "250 objects");

  /* A cache that cannot hold them all is emptied as the save goes. */
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_cache_bytes = 24000;
  Loaded small(source, false, &limits);
  ASSERT_EQ(small.result, GPDF_OK);
  EXPECT_EQ(saved(small), out);
  EXPECT_LT(gpdf_doc_cached_bytes(small.doc), 24000u);
  EXPECT_FALSE(small.reported(GPDF_DIAG_LIMIT_CACHE));
  /* One too small to get through is refused, not cut short. */
  limits.max_cache_bytes = 500;
  Loaded tiny(source, false, &limits);
  ASSERT_EQ(tiny.result, GPDF_OK);
  EXPECT_EQ(saved(tiny), refused(GPDF_ERR_LIMIT));
}

TEST(Save, CompressesOnlyWhatGains) {
  const string long_data(400, 'a');
  /* Nothing to gain: every byte unlike its neighbors. */
  string random;
  uint32_t x = 1;
  for (int i = 0; i < 400; i++) {
    x = x * 1103515245u + 12345u;
    random += static_cast<char>(x >> 16);
  }
  const string source = file({"<</Type /Catalog /Pages 2 0 R /A 3 0 R /B 4 0 R"
                              " /C 5 0 R /D 6 0 R /E 7 0 R"
                              " /F 8 0 R /G 9 0 R /H 10 0 R>>",
      PAGES, stream(long_data), stream(long_data, "/Type /Metadata "),
      stream("abcdefgh"),
      stream(long_data, "/Filter [] /DecodeParms <</Predictor 12>> "),
      stream(long_data, "/Filter /ASCIIHexDecode "), stream(random),
      /* A filter that names nothing is none, and a type held elsewhere may
       * be any. */
      stream(long_data, "/Filter 99 0 R /F 99 0 R "),
      stream(long_data, "/Type 11 0 R "), "/Metadata"});
  Loaded l(source);
  const GPDF_SaveOptions plain = with(GPDF_STRUCTURE_TABLE);
  const GPDF_SaveOptions packed = with(GPDF_STRUCTURE_TABLE, true);
  const string as_is = saved(l, &plain);
  const string out = saved(l, &packed);
  EXPECT_LT(out.size(), as_is.size() - 700);
  Loaded back(out, true);
  ASSERT_EQ(back.result, GPDF_OK);
  const auto filter = [&](uint32_t number) {
    const GPDF_Object * object = nullptr;
    EXPECT_EQ(
        gpdf_doc_resolve(back.doc, GPDF_Ref{number, 0}, &object), GPDF_OK);
    const GPDF_Object * value = gpdf_dictionary_find(object, "Filter");
    if (!value) {
      return string("none");
    }
    const uint8_t * bytes = nullptr;
    size_t length = 0;
    return gpdf_object_name(value, &bytes, &length) == GPDF_OK
        ? string(reinterpret_cast<const char *>(bytes), length)
        : string("other");
  };
  EXPECT_EQ(filter(3), "FlateDecode");
  EXPECT_EQ(filter(4), "none");
  EXPECT_EQ(filter(5), "none");
  EXPECT_EQ(filter(6), "FlateDecode");
  EXPECT_EQ(filter(7), "ASCIIHexDecode");
  EXPECT_EQ(filter(8), "none");
  EXPECT_EQ(filter(9), "FlateDecode");
  EXPECT_EQ(filter(10), "none");
  Loaded same(out, true);
  EXPECT_EQ(saved(same, &packed), out);
  EXPECT_EQ(out.find("/DecodeParms"), out.rfind("/DecodeParms"));
  EXPECT_EQ(out.find("/Predictor 12"), string::npos) << "parameters kept";
}

TEST(Save, Identifiers) {
  const uint8_t given[] = {1, 2, 3};
  GPDF_SaveOptions options = with(GPDF_STRUCTURE_TABLE);
  const auto id = [](const string & out) {
    const size_t at = out.find("/ID [");
    return out.substr(at, out.find(']', out.find('>', at + 5)) + 1 - at);
  };
  Loaded has(file({CATALOG, PAGES}, " /ID [(mine) (old)]"));
  const string made = id(saved(has, &options));
  EXPECT_EQ(made.substr(0, 11), "/ID [(mine)") << made;
  EXPECT_EQ(made.find("(old)"), string::npos);
  options.id = given;
  options.id_length = 3;
  EXPECT_EQ(id(saved(has, &options)), "/ID [(mine)<010203>]");

  Loaded none(file({CATALOG, PAGES}));
  EXPECT_EQ(id(saved(none, &options)), "/ID [<010203><010203>]");

  /* Made from what is written: other content, another identifier. */
  Loaded other(file({CATALOG, "<</Type /Pages /Kids [] /Count 1>>"}));
  options.id = nullptr;
  options.id_length = 0;
  Loaded same(file({CATALOG, PAGES}));
  EXPECT_EQ(saved(none, &options), saved(same, &options));
  const string one = saved(none, &options);
  const string two = saved(other, &options);
  EXPECT_NE(one.substr(one.find("/ID [")), two.substr(two.find("/ID [")));

  /* An identifier held in objects of its own, and one that is no string. */
  Loaded indirect(file({CATALOG, PAGES, "(far)", "[3 0 R (b)]"}, " /ID 4 0 R"));
  EXPECT_EQ(saved(indirect, &options).find("/ID [(far)") != string::npos, true);
  Loaded odd(file({CATALOG, PAGES}, " /ID [12 (b)]"));
  EXPECT_NE(saved(odd, &options).substr(0, 1), "<");
}

TEST(Save, RootAndInformationWrittenInTheTrailer) {
  const string source =
      "%PDF-1.7\n1 0 obj\n" + PAGES + "\nendobj\ntrailer\n"
      "<</Root <</Type /Catalog /Pages 1 0 R>> /Info <</Title (t)>>>>\n";
  Loaded l(source);
  ASSERT_EQ(l.result, GPDF_OK);
  const GPDF_SaveOptions table = with(GPDF_STRUCTURE_TABLE);
  const string out = saved(l, &table);
  EXPECT_NE(out.find("/Root 1 0 R/Info 2 0 R"), string::npos) << out;
  Loaded back(out, true);
  EXPECT_EQ(back.result, GPDF_OK);
}

TEST(Save, DamageIsWrittenAsRepaired) {
  /* A length that is wrong, and an object that nothing can parse. */
  const string source = file({"<</Type /Catalog /Pages 2 0 R /S 3 0 R /B 4 0 R>>",
      PAGES, "<</Length 2>>\nstream\nlonger than it says\nendstream", "[[[["});
  Loaded l(source);
  ASSERT_EQ(l.result, GPDF_OK);
  const string out = saved(l);
  size_t lost = 0;
  const GPDF_Diagnostics * said = gpdf_doc_diagnostics(l.doc);
  for (size_t i = 0; i < gpdf_diagnostics_count(said); i++) {
    lost += gpdf_diagnostics_get(said, i)->code == GPDF_DIAG_SAVE_OBJECT_LOST;
  }
  EXPECT_EQ(lost, 1u);
  Loaded back(out, true);
  ASSERT_EQ(back.result, GPDF_OK);
  const GPDF_Object * object = nullptr;
  ASSERT_EQ(gpdf_doc_resolve(back.doc, GPDF_Ref{3, 0}, &object), GPDF_OK);
  const uint8_t * data = nullptr;
  size_t length = 0;
  ASSERT_EQ(gpdf_stream_data(object, &data, &length), GPDF_OK);
  EXPECT_EQ(string(reinterpret_cast<const char *>(data), length),
      "longer than it says");
  ASSERT_EQ(gpdf_doc_resolve(back.doc, GPDF_Ref{4, 0}, &object), GPDF_OK);
  EXPECT_EQ(gpdf_object_type(object), GPDF_OBJECT_NULL);

  /* Strictly read, the same object stops the save before it writes. */
  Loaded strict(file({CATALOG, PAGES, "[[[["}), true);
  ASSERT_EQ(strict.result, GPDF_OK);
  EXPECT_NE(saved(strict).substr(0, 1), "<"); /* Nothing reaches it. */
  Loaded reaching(
      file({"<</Type /Catalog /Pages 2 0 R /B 3 0 R>>", PAGES, "[[[["}), true);
  ASSERT_EQ(reaching.result, GPDF_OK);
  EXPECT_EQ(saved(reaching), refused(GPDF_ERR_CORRUPT));
}

TEST(Save, SignaturesAreNotBrokenUnasked) {
  const string signature =
      "<</Type /Sig /ByteRange [0 1 2 3] /Contents <00>>>";
  const string sources[] = {
      file({"<</Type /Catalog /Pages 2 0 R /F 3 0 R>>", PAGES, signature}),
      file({"<</Type /Catalog /Pages 2 0 R /F 3 0 R>>", PAGES,
          "<</FT /Sig /V " + signature + ">>"}),
  };
  for (const string & source : sources) {
    Loaded l(source);
    GPDF_SaveOptions options = {};
    options.mode = GPDF_SAVE_REWRITE;
    EXPECT_EQ(saved(l, &options), refused(GPDF_ERR_UNSUPPORTED));
    EXPECT_TRUE(l.reported(GPDF_DIAG_SIGNED));
    /* Unasked, a signed file is appended to: here with nothing to append. */
    EXPECT_EQ(saved(l), source);
    options.mode = GPDF_SAVE_AUTO;
    options.break_signatures = true;
    EXPECT_NE(saved(l, &options).substr(0, 1), "<");
  }
  /* A range or contents alone is no signature, and one nothing reaches is
   * dropped with it. */
  Loaded unsigned_(file({"<</Type /Catalog /Pages 2 0 R /F 3 0 R /G 4 0 R>>",
      PAGES, "<</ByteRange [0 1 2 3]>>", "<</Contents (text)>>", signature}));
  EXPECT_NE(saved(unsigned_).substr(0, 1), "<");
}

TEST(Save, Refusals) {
  Loaded encrypted(file({CATALOG, PAGES, "<</Filter /Standard>>"},
      " /Encrypt 3 0 R"));
  ASSERT_EQ(encrypted.result, GPDF_OK);
  EXPECT_EQ(saved(encrypted), refused(GPDF_ERR_UNSUPPORTED));

  Loaded l(file({CATALOG, PAGES}));
  uint8_t * data = nullptr;
  size_t length = 0;
  GPDF_SaveOptions options = {};
  const auto write = [](void *, const void *, size_t) { return GPDF_OK; };
  EXPECT_EQ(gpdf_doc_save(nullptr, nullptr, write, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_save(l.doc, nullptr, nullptr, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_save_to_memory(nullptr, nullptr, &data, &length),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_save_to_memory(l.doc, nullptr, nullptr, &length),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_save_to_memory(l.doc, nullptr, &data, nullptr),
      GPDF_ERR_INVALID);
  options.structure = GPDF_STRUCTURE_COUNT;
  EXPECT_EQ(saved(l, &options), refused(GPDF_ERR_INVALID));
  options = {};
  options.id = reinterpret_cast<const uint8_t *>("x");
  EXPECT_EQ(saved(l, &options), refused(GPDF_ERR_INVALID));
}

struct Sink {
  string got;
  size_t calls = 0;
  size_t fail_at = SIZE_MAX;
};

GPDF_Result to_sink(void * context, const void * bytes, size_t length) {
  Sink * sink = static_cast<Sink *>(context);
  if (sink->calls++ == sink->fail_at) {
    return GPDF_ERR_IO;
  }
  sink->got.append(static_cast<const char *>(bytes), length);
  return GPDF_OK;
}

TEST(Save, TheWriterTakesPiecesAndCanStop) {
  /* Data longer than what is gathered, so there are several calls. */
  const string big(200000, 'x');
  const string source = file({"<</Type /Catalog /Pages 2 0 R /A 3 0 R /B 4 0 R>>",
      PAGES, stream(big), stream(string(70000, 'y'))});
  Loaded l(source);
  for (GPDF_Structure structure :
      {GPDF_STRUCTURE_TABLE, GPDF_STRUCTURE_STREAMS}) {
    const GPDF_SaveOptions options = with(structure);
    Sink all;
    ASSERT_EQ(gpdf_doc_save(l.doc, &options, to_sink, &all), GPDF_OK);
    EXPECT_EQ(all.got, saved(l, &options));
    EXPECT_GE(all.calls, 4u);
    for (size_t at = 0; at < all.calls; at++) {
      Sink stops;
      stops.fail_at = at;
      EXPECT_EQ(
          gpdf_doc_save(l.doc, &options, to_sink, &stops), GPDF_ERR_IO);
      EXPECT_EQ(stops.calls, at + 1);
    }
  }
}

/* ---- The filters written ------------------------------------------------ */

string decode(const string & filter, const uint8_t * data, size_t length) {
  GPDF_Arena * arena = nullptr;
  GPDF_Parsed parsed;
  const GPDF_Object * made = nullptr;
  GPDF_Decoded decoded = {};
  EXPECT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK);
  EXPECT_EQ(gpdf_object_parse(
                arena, filter.data(), filter.size(), nullptr, &parsed),
      GPDF_OK);
  EXPECT_EQ(gpdf_object_new_stream(arena, parsed.object, data, length, &made),
      GPDF_OK);
  EXPECT_EQ(gpdf_stream_decode(made, nullptr, &decoded), GPDF_OK);
  EXPECT_EQ(decoded.failure.code, GPDF_DIAG_NONE);
  string out(reinterpret_cast<char *>(decoded.data), decoded.length);
  gpdf_decoded_clear(&decoded, nullptr);
  gpdf_arena_destroy(arena);
  return out;
}

string noise(size_t length) {
  string out;
  uint32_t x = 1;
  for (size_t i = 0; i < length; i++) {
    x = x * 1103515245u + 12345u;
    out += static_cast<char>(i % 97 < 8 ? 0 : x >> 16);
  }
  return out;
}

TEST(Encode, WhatIsEncodedDecodes) {
  const struct {
    GPDF_Encoding encoding;
    const char * dictionary;
  } forms[] = {{GPDF_ENCODE_FLATE, "<</Filter /FlateDecode>>"},
      {GPDF_ENCODE_ASCII_HEX, "<</Filter /ASCIIHexDecode>>"},
      {GPDF_ENCODE_ASCII85, "<</Filter /ASCII85Decode>>"}};
  for (const auto & form : forms) {
    for (size_t length :
        {0u, 1u, 2u, 3u, 4u, 5u, 31u, 32u, 33u, 4000u, 100000u}) {
      for (const string & data : {noise(length), string(length, '\0'),
               string(length, '\xff')}) {
        uint8_t * out = nullptr;
        size_t size = 0;
        ASSERT_EQ(gpdf_encode(nullptr, form.encoding, data.data(), data.size(),
                      &out, &size),
            GPDF_OK);
        EXPECT_EQ(decode(form.dictionary, out, size), data)
            << form.dictionary << " " << length;
        free(out);
      }
    }
  }
}

TEST(Encode, TheAsciiForms) {
  const auto encoded = [](GPDF_Encoding encoding, const string & data) {
    uint8_t * out = nullptr;
    size_t size = 0;
    EXPECT_EQ(gpdf_encode(nullptr, encoding, data.data(), data.size(), &out,
                  &size),
        GPDF_OK);
    string text(reinterpret_cast<char *>(out), size);
    free(out);
    return text;
  };
  EXPECT_EQ(encoded(GPDF_ENCODE_ASCII_HEX, "\x01\xab"), "01AB>");
  EXPECT_EQ(encoded(GPDF_ENCODE_ASCII_HEX, string(33, 'A')).find('\n'), 64u);
  EXPECT_EQ(encoded(GPDF_ENCODE_ASCII85, "Man "), "9jqo^~>");
  EXPECT_EQ(encoded(GPDF_ENCODE_ASCII85, "\0\0\0\0"s), "z~>");
  EXPECT_EQ(encoded(GPDF_ENCODE_ASCII85, "\0\0\0"s), "!!!!~>");
  EXPECT_EQ(encoded(GPDF_ENCODE_ASCII85, string(64, 'A')).find('\n'), 75u);
  EXPECT_EQ(encoded(GPDF_ENCODE_ASCII85, ""), "~>");
}

TEST(Encode, ThePredictorDecodes) {
  const struct {
    uint32_t colors, bits, columns;
    size_t width;
  } shapes[] = {{1, 8, 1, 1}, {3, 8, 17, 51}, {4, 16, 5, 40}, {1, 1, 20, 3},
      {1, 4, 7, 4}, {2, 2, 9, 5}};
  for (const auto & shape : shapes) {
    const string data = noise(shape.width * 23);
    uint8_t * predicted = nullptr;
    size_t size = 0;
    ASSERT_EQ(gpdf_encode_png_predictor(nullptr, shape.colors, shape.bits,
                  shape.columns, data.data(), data.size(), &predicted, &size),
        GPDF_OK);
    EXPECT_EQ(size, data.size() + 23);
    uint8_t * packed = nullptr;
    size_t packed_size = 0;
    ASSERT_EQ(gpdf_encode(nullptr, GPDF_ENCODE_FLATE, predicted, size, &packed,
                  &packed_size),
        GPDF_OK);
    const string dictionary =
        "<</Filter /FlateDecode /DecodeParms <</Predictor 15 /Colors " +
        std::to_string(shape.colors) + " /BitsPerComponent " +
        std::to_string(shape.bits) + " /Columns " +
        std::to_string(shape.columns) + ">>>>";
    EXPECT_EQ(decode(dictionary, packed, packed_size), data) << dictionary;
    free(predicted);
    free(packed);
  }
}

TEST(Encode, ThePredictorChoosesByRow) {
  /* A constant, a ramp, a repeat of the row above, and a slope: each of the
   * filters is the nearest to zero for one of them. */
  string data = string(32, '\0');
  for (int i = 0; i < 32; i++) {
    data += static_cast<char>(i + 1);
  }
  data += data.substr(32, 32);
  uint8_t * out = nullptr;
  size_t size = 0;
  ASSERT_EQ(gpdf_encode_png_predictor(
                nullptr, 1, 8, 32, data.data(), data.size(), &out, &size),
      GPDF_OK);
  EXPECT_EQ(out[0], 0);
  EXPECT_EQ(out[33], 1);
  EXPECT_EQ(out[66], 2);
  free(out);
}

TEST(Encode, Arguments) {
  uint8_t * out = nullptr;
  size_t size = 0;
  const char data[] = "abcd";
  EXPECT_EQ(gpdf_encode(nullptr, GPDF_ENCODE_COUNT, data, 4, &out, &size),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_encode(nullptr, GPDF_ENCODE_FLATE, nullptr, 4, &out, &size),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_encode(nullptr, GPDF_ENCODE_FLATE, data, 4, nullptr, &size),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_encode(nullptr, GPDF_ENCODE_FLATE, data, 4, &out, nullptr),
      GPDF_ERR_INVALID);
  const auto predict = [&](uint32_t colors, uint32_t bits, uint32_t columns,
                           size_t length) {
    return gpdf_encode_png_predictor(
        nullptr, colors, bits, columns, data, length, &out, &size);
  };
  EXPECT_EQ(predict(0, 8, 1, 4), GPDF_ERR_INVALID);
  EXPECT_EQ(predict(1, 3, 1, 4), GPDF_ERR_INVALID);
  EXPECT_EQ(predict(1, 8, 0, 4), GPDF_ERR_INVALID);
  EXPECT_EQ(predict(1, 8, 3, 4), GPDF_ERR_INVALID);
  EXPECT_EQ(predict(UINT32_MAX, 16, UINT32_MAX, 4), GPDF_ERR_LIMIT);
  EXPECT_EQ(gpdf_encode_png_predictor(
                nullptr, 1, 8, 1, nullptr, 4, &out, &size),
      GPDF_ERR_INVALID);
}

/* ---- Allocation failure ------------------------------------------------- */

TEST(AllocationFailure, SavingAndEncoding) {
  const string source = file({"<</Type /Catalog /Pages 2 0 R /A 3 0 R>>", PAGES,
      stream(string(500, 'a')), "(info)"}, " /Info 4 0 R /ID [(a) (b)]");
  string expected;
  for (GPDF_Structure structure :
      {GPDF_STRUCTURE_STREAMS, GPDF_STRUCTURE_TABLE}) {
    const GPDF_SaveOptions options = with(structure, true);
    {
      Loaded l(source);
      expected = saved(l, &options);
    }
    for (size_t at = 0;; at++) {
      Failing failing;
      GPDF_Source * from = nullptr;
      GPDF_Doc * doc = nullptr;
      ASSERT_EQ(gpdf_source_create_memory(
                    nullptr, source.data(), source.size(), &from),
          GPDF_OK);
      ASSERT_EQ(gpdf_doc_load(&failing.allocator, from, nullptr, &doc), GPDF_OK);
      failing.left = at;
      uint8_t * data = nullptr;
      size_t length = 0;
      const GPDF_Result r =
          gpdf_doc_save_to_memory(doc, &options, &data, &length);
      if (failing.failed) {
        EXPECT_EQ(r, GPDF_ERR_OOM) << at;
      } else {
        ASSERT_EQ(r, GPDF_OK);
        EXPECT_EQ(string(reinterpret_cast<char *>(data), length), expected);
        failing.allocator.free_fn(&failing, data);
      }
      failing.left = SIZE_MAX;
      gpdf_doc_free(doc);
      gpdf_source_destroy(from);
      EXPECT_EQ(failing.live, 0u) << at;
      if (!failing.failed) {
        break;
      }
    }
  }
  const string data = noise(300);
  for (size_t at = 0;; at++) {
    Failing failing;
    failing.left = at;
    uint8_t * out = nullptr;
    size_t size = 0;
    const GPDF_Result r = gpdf_encode_png_predictor(
        &failing.allocator, 1, 8, 30, data.data(), 300, &out, &size);
    GPDF_Result all = r;
    for (GPDF_Encoding encoding : {GPDF_ENCODE_FLATE, GPDF_ENCODE_ASCII_HEX,
             GPDF_ENCODE_ASCII85}) {
      uint8_t * more = nullptr;
      if (all == GPDF_OK) {
        all = gpdf_encode(
            &failing.allocator, encoding, data.data(), 300, &more, &size);
        failing.allocator.free_fn(&failing, more);
      }
    }
    failing.allocator.free_fn(&failing, out);
    EXPECT_EQ(failing.live, 0u) << at;
    EXPECT_EQ(all, failing.failed ? GPDF_ERR_OOM : GPDF_OK) << at;
    if (!failing.failed) {
      break;
    }
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
