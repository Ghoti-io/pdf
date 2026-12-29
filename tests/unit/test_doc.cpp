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
 * Loading documents: each way a file can locate its objects, what refuses one,
 * every limit, and every allocation and read failing.
 */

#include <ghoti.io/compress/compress.h>
#include <ghoti.io/compress/stream.h>
#include <ghoti.io/pdf/pdf.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

using std::string;
using namespace std::string_literals;

namespace {

/** Writes a file and remembers where each object starts. */
struct Builder {
  string out = "%PDF-1.7\n";
  std::map<unsigned, size_t> offsets;

  size_t object(unsigned number, const string & body, unsigned gen = 0) {
    size_t at = out.size();
    offsets[number] = at;
    out += std::to_string(number) + " " + std::to_string(gen) + " obj\n" +
        body + "\nendobj\n";
    return at;
  }

  size_t stream(unsigned number, const string & entries, const string & data) {
    return object(number,
        "<<" + entries + " /Length " + std::to_string(data.size()) +
            ">>\nstream\n" + data + "\nendstream");
  }

  static string entry(size_t offset, unsigned gen, char kind) {
    char line[32];
    snprintf(line, sizeof line, "%010zu %05u %c \n", offset, gen, kind);
    return line;
  }

  /** A table of the numbers given, each its own subsection, and a trailer. */
  size_t table(const std::vector<unsigned> & numbers, const string & trailer,
      bool finish = true) {
    size_t at = out.size();
    out += "xref\n";
    for (unsigned n : numbers) {
      out += std::to_string(n) + " 1\n";
      out += n ? entry(offsets[n], 0, 'n') : entry(0, 65535, 'f');
    }
    out += "trailer\n<<" + trailer + ">>\n";
    if (finish) {
      startxref(at);
    }
    return at;
  }

  void startxref(size_t at) {
    out += "startxref\n" + std::to_string(at) + "\n%%EOF\n";
  }
};

/** An entry of a cross-reference stream with widths 1 4 2. */
string row(unsigned type, uint32_t second, unsigned third) {
  string r;
  r += (char)type;
  for (int shift = 24; shift >= 0; shift -= 8) {
    r += (char)(second >> shift);
  }
  r += (char)(third >> 8);
  r += (char)third;
  return r;
}

string deflated(const string & plain) {
  string out(plain.size() + plain.size() / 8 + 128, '\0');
  size_t length = 0;
  EXPECT_EQ(gcomp_encode_buffer(gcomp_registry_default(), "zlib", nullptr,
                plain.data(), plain.size(), &out[0], out.size(), &length),
      GCOMP_OK);
  out.resize(length);
  return out;
}

const char * const CATALOG = "<</Type /Catalog /Pages 2 0 R>>";
const char * const PAGES = "<</Type /Pages /Kids [] /Count 0>>";

/** The smallest document: a catalog, a page tree, a table. */
Builder minimal(const string & extra = "") {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.table({0, 1, 2}, "/Size 3 /Root 1 0 R" + extra);
  return b;
}

/**
 * Objects 1, 2 and 5 in object stream 3, the catalog among them, and
 * cross-reference stream 4.
 */
Builder modern(bool compress = false, const string & extra = "") {
  Builder b;
  const string one = CATALOG;
  const string two = PAGES;
  const string five = "(five)";
  const string head = "1 0 2 " + std::to_string(one.size() + 1) + " 5 " +
      std::to_string(one.size() + two.size() + 2) + " ";
  const string body = head + one + " " + two + " " + five;
  b.stream(3,
      "/Type /ObjStm /N 3 /First " + std::to_string(head.size()) +
          (compress ? " /Filter /FlateDecode" : ""),
      compress ? deflated(body) : body);
  const size_t xref = b.out.size();
  string rows = row(0, 0, 65535) + row(2, 3, 0) + row(2, 3, 1) +
      row(1, b.offsets[3], 0) + row(1, xref, 0) + row(2, 3, 2);
  b.stream(4,
      "/Type /XRef /Size 6 /W [1 4 2] /Root 1 0 R" + extra +
          (compress ? " /Filter /FlateDecode" : ""),
      compress ? deflated(rows) : rows);
  b.startxref(xref);
  return b;
}

struct Loaded {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  GPDF_Result result = GPDF_ERR_INTERNAL;
  GPDF_Diagnostic failure = {};
  string bytes;

  /* Strict unless said otherwise, so that what is wrong is seen. */
  explicit Loaded(const string & file, const GPDF_Limits * limits = nullptr,
      bool strict = true)
      : bytes(file) {
    EXPECT_EQ(gpdf_source_create_memory(
                  nullptr, bytes.data(), bytes.size(), &source),
        GPDF_OK);
    GPDF_LoadOptions options = {};
    options.limits = limits;
    options.failure = &failure;
    options.strict = strict;
    result = gpdf_doc_load(nullptr, source, &options, &doc);
  }
  Loaded(const Loaded &) = delete;
  ~Loaded() {
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }

  /** The object's canonical text, or the result's name. */
  string show(uint32_t number, uint16_t generation = 0) {
    const GPDF_Object * object = nullptr;
    GPDF_Result r = gpdf_doc_resolve(doc, {number, generation}, &object);
    if (r != GPDF_OK) {
      return gpdf_result_string(r);
    }
    char * text = nullptr;
    size_t length = 0;
    EXPECT_EQ(gpdf_object_dump(nullptr, object, &text, &length), GPDF_OK);
    string out(text, length);
    gpdf_allocator_default()->free_fn(gpdf_allocator_default()->ctx, text);
    return out;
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

  size_t diagnostics() {
    return gpdf_diagnostics_count(gpdf_doc_diagnostics(doc));
  }
};

void refused(const string & file, GPDF_Result result,
    GPDF_DiagnosticCode code, const GPDF_Limits * limits = nullptr) {
  Loaded l(file, limits);
  EXPECT_EQ(l.result, result) << file;
  EXPECT_EQ(l.failure.code, code) << file;
  EXPECT_EQ(l.doc, nullptr);
}

string replaced(string s, const string & from, const string & to) {
  size_t at = s.find(from);
  EXPECT_NE(at, string::npos) << from;
  return s.replace(at, from.size(), to);
}

GPDF_Limits defaults() {
  GPDF_Limits l;
  gpdf_limits_default(&l);
  return l;
}

} // namespace

TEST(Table, TheSmallestDocument) {
  Loaded l(minimal().out);
  ASSERT_EQ(l.result, GPDF_OK) << gpdf_diagnostic_string(l.failure.code);
  EXPECT_EQ(l.diagnostics(), 0u);
  unsigned major = 0;
  unsigned minor = 0;
  ASSERT_EQ(gpdf_doc_header_version(l.doc, &major, &minor), GPDF_OK);
  EXPECT_EQ(major, 1u);
  EXPECT_EQ(minor, 7u);
  EXPECT_EQ(gpdf_doc_object_limit(l.doc), 3u);
  EXPECT_FALSE(gpdf_doc_is_encrypted(l.doc));
  EXPECT_NE(gpdf_dictionary_find(gpdf_doc_trailer(l.doc), "Root"), nullptr);
  EXPECT_NE(l.show(1).find("/Catalog"), string::npos);
  EXPECT_NE(l.show(2).find("/Pages"), string::npos);
  /* Nothing there: free, absent, another generation. */
  EXPECT_EQ(l.show(0), "null");
  EXPECT_EQ(l.show(99), "null");
  EXPECT_EQ(l.show(1, 1), "null");
  GPDF_Entry e;
  ASSERT_EQ(gpdf_doc_entry(l.doc, 2, &e), GPDF_OK);
  EXPECT_EQ(e.kind, GPDF_ENTRY_OFFSET);
  EXPECT_EQ(e.offset, minimal().offsets[2]);
  ASSERT_EQ(gpdf_doc_entry(l.doc, 0, &e), GPDF_OK);
  EXPECT_EQ(e.kind, GPDF_ENTRY_FREE);
}

TEST(Table, TheNewestRevisionCounts) {
  Builder b = minimal();
  const size_t first = b.out.rfind("xref\n0 1");
  b.object(2, "<</Type /Pages /Kids [] /Count 7>>");
  b.object(3, "(added)");
  b.table({2, 3},
      "/Size 4 /Root 1 0 R /Prev " + std::to_string(first));
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK) << gpdf_diagnostic_string(l.failure.code);
  EXPECT_NE(l.show(2).find("/Count 7"), string::npos);
  EXPECT_EQ(l.show(3), "(added)");
  EXPECT_NE(l.show(1).find("/Catalog"), string::npos);

  /* A later revision that frees an object hides it. */
  const size_t second = b.out.rfind("xref\n2 1");
  size_t at = b.out.size();
  b.out += "xref\n3 1\n" + Builder::entry(0, 1, 'f') +
      "trailer\n<</Size 4 /Root 1 0 R /Prev " + std::to_string(second) +
      ">>\n";
  b.startxref(at);
  Loaded after(b.out);
  ASSERT_EQ(after.result, GPDF_OK);
  EXPECT_EQ(after.show(3), "null");
  EXPECT_NE(after.show(2).find("/Count 7"), string::npos);
}

TEST(Table, GenerationsPast65535) {
  /* On a free entry, or one that leads nowhere, it is only odd. */
  const Builder b = minimal();
  const string head = Builder::entry(0, 65535, 'f');
  for (const string & to :
      {"0000000000 65536 f \n"s, "0000000000 65536 n \n"s}) {
    Loaded l(replaced(b.out, head, to));
    ASSERT_EQ(l.result, GPDF_OK) << to;
    EXPECT_TRUE(l.reported(GPDF_DIAG_XREF_SHAPE)) << to;
  }
  refused(replaced(b.out, Builder::entry(b.offsets.at(2), 0, 'n'),
              "0000000058 65536 n \n"),
      GPDF_ERR_CORRUPT, GPDF_DIAG_XREF_BROKEN);
}

TEST(Table, SizeHidesWhatIsAtOrAboveIt) {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.object(3, "(beyond)");
  b.table({0, 1, 2, 3}, "/Size 3 /Root 1 0 R");
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "null");
  EXPECT_TRUE(l.reported(GPDF_DIAG_XREF_BEYOND_SIZE));
}

TEST(Table, ShapesAcceptedAndReported) {
  const Builder b = minimal();
  /* Nineteen-byte entries. */
  string short_lines = b.out;
  for (size_t at; (at = short_lines.find(" \n")) != string::npos;) {
    short_lines.erase(at, 1);
  }
  /* A table said to start at 1. */
  Builder off;
  off.object(1, CATALOG);
  off.object(2, PAGES);
  const size_t at = off.out.size();
  off.out += "xref\n1 3\n" + Builder::entry(0, 65535, 'f') +
      Builder::entry(off.offsets[1], 0, 'n') +
      Builder::entry(off.offsets[2], 0, 'n') +
      "trailer\n<</Size 3 /Root 1 0 R>>\n";
  off.startxref(at);
  /* An object in use at offset 0. */
  const string zero = replaced(b.out, Builder::entry(b.offsets.at(2), 0, 'n'),
      Builder::entry(0, 0, 'n'));
  for (const string & file : {short_lines, off.out, zero}) {
    Loaded l(file);
    ASSERT_EQ(l.result, GPDF_OK) << file;
    EXPECT_TRUE(l.reported(GPDF_DIAG_XREF_SHAPE)) << file;
    EXPECT_NE(l.show(1).find("/Catalog"), string::npos) << file;
  }
  Loaded l(zero);
  EXPECT_EQ(l.show(2), "null");
}

TEST(Header, BytesBeforeIt) {
  /* Offsets counted from the header, or from the start of the file. */
  Loaded junk("junk\n" + minimal().out);
  ASSERT_EQ(junk.result, GPDF_OK);
  EXPECT_TRUE(junk.reported(GPDF_DIAG_HEADER_OFFSET));
  EXPECT_NE(junk.show(2).find("/Pages"), string::npos);
  GPDF_Entry e;
  ASSERT_EQ(gpdf_doc_entry(junk.doc, 2, &e), GPDF_OK);
  EXPECT_EQ(e.offset, minimal().offsets[2] + 5);

  Builder b;
  b.out = "junk\n" + b.out;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.table({0, 1, 2}, "/Size 3 /Root 1 0 R");
  Loaded absolute(b.out);
  ASSERT_EQ(absolute.result, GPDF_OK);
  EXPECT_NE(absolute.show(2).find("/Pages"), string::npos);
}

TEST(Stream, XrefAndObjectStreams) {
  for (bool compress : {false, true}) {
    Loaded l(modern(compress).out);
    ASSERT_EQ(l.result, GPDF_OK) << gpdf_diagnostic_string(l.failure.code);
    EXPECT_EQ(l.diagnostics(), 0u);
    EXPECT_NE(l.show(1).find("/Catalog"), string::npos);
    EXPECT_NE(l.show(2).find("/Pages"), string::npos);
    EXPECT_EQ(l.show(5), "(five)");
    EXPECT_EQ(l.show(5, 1), "null");
    GPDF_Entry e;
    ASSERT_EQ(gpdf_doc_entry(l.doc, 5, &e), GPDF_OK);
    EXPECT_EQ(e.kind, GPDF_ENTRY_COMPRESSED);
    EXPECT_EQ(e.stream, 3u);
    EXPECT_EQ(e.index, 2u);
  }
}

TEST(Stream, WidthsAndIndex) {
  /* No type field, one-byte generation left out, two subsections. */
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  const size_t xref = b.out.size();
  auto three = [](size_t v) {
    return string({(char)(v >> 16), (char)(v >> 8), (char)v});
  };
  b.stream(7, "/Type /XRef /Size 8 /W [0 3 0] /Index [1 2 7 1] /Root 1 0 R",
      three(b.offsets[1]) + three(b.offsets[2]) + three(xref) + "extra");
  b.startxref(xref);
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK) << gpdf_diagnostic_string(l.failure.code);
  EXPECT_NE(l.show(2).find("/Pages"), string::npos);
  EXPECT_NE(l.show(7).find("/XRef"), string::npos);
  EXPECT_EQ(l.show(3), "null");
  EXPECT_TRUE(l.reported(GPDF_DIAG_XREF_SHAPE)) << "bytes left over";
}

TEST(Stream, HybridFilesShowWhatTheTableHides) {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  const string hidden = "4 0 (hidden)";
  b.stream(3, "/Type /ObjStm /N 1 /First 4", hidden);
  const size_t stream = b.out.size();
  b.stream(5, "/Type /XRef /Size 6 /W [1 4 2] /Index [4 1]", row(2, 3, 0));
  const size_t at = b.out.size();
  b.out += "xref\n0 6\n" + Builder::entry(0, 65535, 'f') +
      Builder::entry(b.offsets[1], 0, 'n') +
      Builder::entry(b.offsets[2], 0, 'n') +
      Builder::entry(b.offsets[3], 0, 'n') + Builder::entry(0, 65535, 'f') +
      Builder::entry(b.offsets[5], 0, 'n') + "trailer\n<</Size 6 /Root 1 0 R " +
      "/XRefStm " + std::to_string(stream) + ">>\n";
  b.startxref(at);
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK) << gpdf_diagnostic_string(l.failure.code);
  EXPECT_EQ(l.show(4), "(hidden)");
}

TEST(Objects, AnIndirectLength) {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.object(3, "<</Length 4 0 R>>\nstream\nabcde\nendstream");
  b.object(4, "5");
  b.table({0, 1, 2, 3, 4}, "/Size 5 /Root 1 0 R");
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "<</Length 4 0 R>>\nstream\nabcde\nendstream");
  /* A length that is its own stream. */
  Loaded self(replaced(b.out, "/Length 4 0 R", "/Length 3 0 R"));
  ASSERT_EQ(self.result, GPDF_OK);
  EXPECT_EQ(self.show(3), gpdf_result_string(GPDF_ERR_CORRUPT));
  EXPECT_TRUE(self.reported(GPDF_DIAG_OBJECT_CYCLE));
}

TEST(Objects, ReferencesAreFollowedOnRequest) {
  Builder b;
  b.object(1, "<</Type /Catalog /A 3 0 R /B 5 0 R /C 9 0 R>>");
  b.object(2, PAGES);
  b.object(3, "4 0 R");
  b.object(4, "(end)");
  b.object(5, "6 0 R");
  b.object(6, "5 0 R");
  b.table({0, 1, 2, 3, 4, 5, 6}, "/Size 7 /Root 1 0 R");
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "4 0 R") << "resolve gives the object as written";
  const GPDF_Object * catalog = nullptr;
  const GPDF_Object * value = nullptr;
  ASSERT_EQ(gpdf_doc_resolve(l.doc, {1, 0}, &catalog), GPDF_OK);
  ASSERT_EQ(gpdf_doc_dictionary_get(l.doc, catalog, "A", &value), GPDF_OK);
  EXPECT_EQ(gpdf_object_type(value), GPDF_OBJECT_STRING);
  EXPECT_EQ(gpdf_doc_dictionary_get(l.doc, catalog, "B", &value),
      GPDF_ERR_CORRUPT);
  for (const char * key : {"C", "Missing"}) {
    ASSERT_EQ(gpdf_doc_dictionary_get(l.doc, catalog, key, &value), GPDF_OK);
    EXPECT_EQ(gpdf_object_type(value), GPDF_OBJECT_NULL) << key;
  }
}

TEST(Objects, StreamsDecodeThroughTheDocument) {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.stream(3, "/Filter 4 0 R /DecodeParms 5 0 R", deflated("\x00" "ab"s));
  b.object(4, "[/FlateDecode]");
  b.object(5, "<</Predictor 12 /Columns 2>>");
  b.table({0, 1, 2, 3, 4, 5}, "/Size 6 /Root 1 0 R");
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK);
  const GPDF_Object * stream = nullptr;
  GPDF_Decoded out;
  ASSERT_EQ(gpdf_doc_resolve(l.doc, {3, 0}, &stream), GPDF_OK);
  ASSERT_EQ(gpdf_doc_stream_decode(l.doc, stream, &out), GPDF_OK);
  EXPECT_EQ(string((char *)out.data, out.length), "ab");
  gpdf_decoded_clear(&out, nullptr);
  EXPECT_EQ(gpdf_doc_stream_decode(l.doc, gpdf_stream_dictionary(stream), &out),
      GPDF_ERR_INVALID);
}

TEST(Refused, NotAPdf) {
  refused("", GPDF_ERR_FORMAT, GPDF_DIAG_NOT_PDF);
  refused("%PDF-x.1\n", GPDF_ERR_FORMAT, GPDF_DIAG_NOT_PDF);
  refused(string(1024, ' ') + minimal().out, GPDF_ERR_FORMAT,
      GPDF_DIAG_NOT_PDF);
}

TEST(Refused, AChainThatCannotBeRead) {
  const string good = minimal().out;
  refused(replaced(good, "startxref", "startxxxx"), GPDF_ERR_CORRUPT,
      GPDF_DIAG_NO_STARTXREF);
  refused(replaced(good, "startxref\n", "startxref\n/"), GPDF_ERR_CORRUPT,
      GPDF_DIAG_NO_STARTXREF);
  const size_t at = good.find("xref\n0 1");
  const string where = "startxref\n" + std::to_string(at);
  for (const string & to :
      {"startxref\n" + std::to_string(at + 1), "startxref\n999999"s}) {
    refused(replaced(good, where, to), GPDF_ERR_CORRUPT,
        GPDF_DIAG_XREF_BROKEN);
  }
  for (const auto & change : std::vector<std::pair<string, string>>{
           {"0 1\n", "0 x\n"}, {"f \n", "q \n"}, {"trailer", "trailex"},
           {"trailer\n<<", "trailer\n["}, {"/Size 3", "/Size /x"},
           {"/Size 3", "/Sizx 3"}}) {
    refused(replaced(good, change.first, change.second), GPDF_ERR_CORRUPT,
        GPDF_DIAG_XREF_BROKEN);
  }
  refused(replaced(good, "/Size 3", "/Size 3 /Prev 1 0 R"), GPDF_ERR_CORRUPT,
      GPDF_DIAG_XREF_BROKEN);
  refused(replaced(good, "/Size 3", "/Size 3 /Prev " + std::to_string(at)),
      GPDF_ERR_CORRUPT, GPDF_DIAG_XREF_LOOP);
  const string stream = modern().out;
  for (const auto & change : std::vector<std::pair<string, string>>{
           {"/W [1 4 2]", "/W [1 4 9]"}, {"/W [1 4 2]", "/W [1 4]  "},
           {"/W [1 4 2]", "/W [0 0 0]"}, {"/Type /XRef", "/Type /XReg"},
           {"/Size 6", "/Size 7"}, {"/Root 1 0 R", "/Index [0]  "}}) {
    refused(replaced(stream, change.first, change.second), GPDF_ERR_CORRUPT,
        GPDF_DIAG_XREF_BROKEN);
  }
}

TEST(Refused, ACatalogThatCannotBeReached) {
  const string good = minimal().out;
  refused(replaced(good, "/Root 1 0 R", "/Roof 1 0 R"), GPDF_ERR_CORRUPT,
      GPDF_DIAG_NO_CATALOG);
  refused(replaced(good, "/Root 1 0 R", "/Root 9 0 R"), GPDF_ERR_CORRUPT,
      GPDF_DIAG_NO_CATALOG);
  refused(replaced(good, "1 0 obj", "7 0 obj"), GPDF_ERR_CORRUPT,
      GPDF_DIAG_OBJECT_MISPLACED);
}

TEST(Refused, AnObjectThatIsNotWhereItIsSaidToBe) {
  Loaded l(replaced(minimal().out, "2 0 obj", "2 1 obj"));
  ASSERT_EQ(l.result, GPDF_OK) << "only what is asked for is read";
  EXPECT_EQ(l.show(2), gpdf_result_string(GPDF_ERR_CORRUPT));
  EXPECT_TRUE(l.reported(GPDF_DIAG_OBJECT_MISPLACED));
}

TEST(Refused, ABadObjectStream) {
  const string good = modern().out;
  for (const auto & change : std::vector<std::pair<string, string>>{
           {"/ObjStm", "/ObjStn"}, {"/N 3", "/N /"}, {"/N 3", "/N 99"},
           {"/First ", "/Firsx "}, {"1 0 2 ", "1 0 x "}}) {
    refused(replaced(good, change.first, change.second), GPDF_ERR_CORRUPT,
        GPDF_DIAG_OBJECT_STREAM);
  }
  /* The number is found wherever the stream lists it. */
  Builder b;
  b.stream(3, "/Type /ObjStm /N 2 /First 8", "2 0 1 4 (b) " +
          string(CATALOG));
  const size_t xref = b.out.size();
  b.stream(4, "/Type /XRef /Size 5 /W [1 4 2] /Root 1 0 R",
      row(0, 0, 65535) + row(2, 3, 0) + row(2, 3, 0) +
          row(1, b.offsets[3], 0) + row(1, xref, 0));
  b.startxref(xref);
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK) << gpdf_diagnostic_string(l.failure.code);
  EXPECT_NE(l.show(1).find("/Catalog"), string::npos);
  EXPECT_EQ(l.show(2), "(b)");
  EXPECT_TRUE(l.reported(GPDF_DIAG_XREF_SHAPE));
}

TEST(Refused, AnObjectStreamInsideItself) {
  Builder b;
  const size_t xref = b.out.size();
  b.stream(4, "/Type /XRef /Size 5 /W [1 4 2] /Root 1 0 R",
      row(0, 0, 65535) + row(2, 3, 0) + row(0, 0, 0) + row(2, 3, 0) +
          row(1, xref, 0));
  b.startxref(xref);
  refused(b.out, GPDF_ERR_CORRUPT, GPDF_DIAG_OBJECT_STREAM);
}

TEST(Encrypted, ItLoadsAndNothingIsDecrypted) {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.stream(3, "", "secret");
  b.table({0, 1, 2, 3}, "/Size 4 /Root 1 0 R /Encrypt <</Filter /Standard>>");
  Loaded l(b.out);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_TRUE(gpdf_doc_is_encrypted(l.doc));
  const GPDF_Object * stream = nullptr;
  GPDF_Decoded out;
  ASSERT_EQ(gpdf_doc_resolve(l.doc, {3, 0}, &stream), GPDF_OK);
  EXPECT_EQ(gpdf_doc_stream_decode(l.doc, stream, &out), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(out.failure.code, GPDF_DIAG_ENCRYPTED);

  Loaded packed(modern(false, " /Encrypt <<>>").out);
  ASSERT_EQ(packed.result, GPDF_OK);
  EXPECT_EQ(packed.show(5), gpdf_result_string(GPDF_ERR_UNSUPPORTED));
  EXPECT_TRUE(packed.reported(GPDF_DIAG_ENCRYPTED));
}

TEST(Bounds, TheSizeOfTheFile) {
  const string file = minimal().out;
  GPDF_Limits l = defaults();
  l.max_file_bytes = file.size();
  EXPECT_EQ(Loaded(file, &l).result, GPDF_OK);
  l.max_file_bytes--;
  refused(file, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_INPUT, &l);
}

TEST(Bounds, ObjectsAndSections) {
  const string file = minimal().out; /* Three entries, three subsections. */
  GPDF_Limits l = defaults();
  l.max_objects = 3;
  l.max_xref_sections = 3;
  EXPECT_EQ(Loaded(file, &l).result, GPDF_OK);
  l.max_objects = 2;
  refused(file, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_NUMBER, &l);
  l = defaults();
  l.max_xref_sections = 2;
  refused(file, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_XREF_SECTIONS, &l);
  /* The same bound on a stream's entries and on a large number. */
  l = defaults();
  l.max_objects = 5;
  refused(modern().out, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_NUMBER, &l);
  l.max_objects = 6;
  EXPECT_EQ(Loaded(modern().out, &l).result, GPDF_OK);
}

TEST(Bounds, Revisions) {
  Builder b = minimal();
  for (int i = 0; i < 2; i++) {
    const size_t previous = b.out.rfind("xref\n", b.out.rfind("trailer"));
    b.table({1}, "/Size 3 /Root 1 0 R /Prev " + std::to_string(previous));
  }
  GPDF_Limits l = defaults();
  l.max_revisions = 3;
  EXPECT_EQ(Loaded(b.out, &l).result, GPDF_OK);
  l.max_revisions = 2;
  refused(b.out, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_REVISIONS, &l);
}

TEST(Bounds, ObjectStreamEntries) {
  GPDF_Limits l = defaults();
  l.max_object_stream_entries = 3;
  EXPECT_EQ(Loaded(modern().out, &l).result, GPDF_OK);
  l.max_object_stream_entries = 2;
  refused(modern().out, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_OBJECT_STREAM, &l);
}

TEST(Bounds, TheCache) {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  std::vector<unsigned> numbers = {0, 1, 2};
  for (unsigned i = 3; i < 43; i++) {
    b.object(i, "(" + string(4000, 'x') + ")");
    numbers.push_back(i);
  }
  b.table(numbers, "/Size 43 /Root 1 0 R");
  GPDF_Limits l = defaults();
  l.max_cache_bytes = 40000;
  Loaded d(b.out, &l);
  ASSERT_EQ(d.result, GPDF_OK);
  unsigned read = 3;
  const GPDF_Object * object = nullptr;
  while (read < 43 &&
      gpdf_doc_resolve(d.doc, {read, 0}, &object) == GPDF_OK) {
    read++;
  }
  ASSERT_LT(read, 43u);
  EXPECT_TRUE(d.reported(GPDF_DIAG_LIMIT_CACHE));
  EXPECT_GE(gpdf_doc_cached_bytes(d.doc), l.max_cache_bytes);
  /* At most one object over, and the arena's block for it. */
  EXPECT_LT(gpdf_doc_cached_bytes(d.doc), l.max_cache_bytes + 16384);
  /* What is kept is still given. */
  EXPECT_EQ(gpdf_doc_resolve(d.doc, {3, 0}, &object), GPDF_OK);
  ASSERT_EQ(gpdf_doc_trim(d.doc), GPDF_OK);
  EXPECT_LT(gpdf_doc_cached_bytes(d.doc), l.max_cache_bytes);
  EXPECT_EQ(gpdf_doc_resolve(d.doc, {read, 0}, &object), GPDF_OK);
}

TEST(Bounds, DecodedBytesAreOfTheDocument) {
  const Builder b = modern(true);
  GPDF_Limits l = defaults();
  l.max_decoded_bytes = 1000;
  Loaded d(b.out, &l);
  ASSERT_EQ(d.result, GPDF_OK) << "decoded once, for many objects";
  EXPECT_EQ(d.show(5), "(five)");
  l.max_decoded_bytes = 60;
  refused(b.out, GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_TOTAL, &l);
}

namespace {

/** Reads a string a few bytes at a time, and fails when told to. */
struct Reader {
  string bytes;
  size_t most = 7;
  long calls = 0;
  long fail_at = -1;
  uint64_t given = 0;
  static GPDF_Result read(void * context, uint64_t offset, void * buffer,
      size_t size, size_t * got) {
    Reader * r = static_cast<Reader *>(context);
    if (r->calls++ == r->fail_at) {
      return GPDF_ERR_IO;
    }
    size_t n = static_cast<size_t>(std::min<uint64_t>(
        std::min(size, r->most), r->bytes.size() - offset));
    memcpy(buffer, r->bytes.data() + offset, n);
    *got = n;
    r->given += n;
    return GPDF_OK;
  }
};

/** Load through `reader` and dump every object; the result of the first failure. */
GPDF_Result walk(GPDF_Source * source, const GPDF_Allocator * allocator,
    string * text) {
  GPDF_Doc * doc = nullptr;
  GPDF_Result result = gpdf_doc_load(allocator, source, nullptr, &doc);
  for (uint32_t i = 0; result == GPDF_OK && i < gpdf_doc_object_limit(doc);
       i++) {
    GPDF_Entry e;
    const GPDF_Object * object = nullptr;
    EXPECT_EQ(gpdf_doc_entry(doc, i, &e), GPDF_OK);
    result = gpdf_doc_resolve(doc, {i, e.generation}, &object);
    if (result == GPDF_OK && text) {
      char * t = nullptr;
      size_t length = 0;
      EXPECT_EQ(gpdf_object_dump(nullptr, object, &t, &length), GPDF_OK);
      text->append(t, length).append("\n");
      gpdf_allocator_default()->free_fn(gpdf_allocator_default()->ctx, t);
    }
  }
  gpdf_doc_free(doc);
  return result;
}

/** A file whose objects and sections are longer than a first window. */
string large() {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  std::vector<unsigned> numbers = {0, 1, 2, 3, 4};
  b.object(3, "(" + string(9000, 'y') + ")");
  b.stream(4, "", string(20000, 'z'));
  /* An object whose end falls just at the end of a window. */
  for (unsigned n = 5; n < 40; n++) {
    b.object(n, "(" + string(4096 - 20 - n, 'w') + ")");
    numbers.push_back(n);
  }
  /* A keyword a long way past its dictionary: a window that ends between them
   * must not give the dictionary alone. */
  b.object(40, "<</Length 3>>\n%" + string(6000, '-') + "\nstream\nabc\nendstream");
  numbers.push_back(40);
  for (unsigned n = 41; n < 400; n++) {
    b.object(n, "0");
    numbers.push_back(n);
  }
  b.table(numbers, "/Size 400 /Root 1 0 R");
  return b.out;
}

} // namespace

namespace {

/* Loaded as a caller loads by default: what is damaged is repaired. */
struct Repaired : Loaded {
  explicit Repaired(const string & file, const GPDF_Limits * limits = nullptr)
      : Loaded(file, limits, false) {}
  bool repaired() { return gpdf_doc_is_repaired(doc); }
};

/* A catalog, a page tree, a string, and a table of them. */
Builder three() {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.object(3, "(third)");
  b.table({0, 1, 2, 3}, "/Size 4 /Root 1 0 R /Info 3 0 R");
  return b;
}

/* The one value in object 3 of a document whose body it is. */
string lenient(const string & body, GPDF_DiagnosticCode code) {
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  b.offsets[3] = b.out.size();
  b.out += body;
  b.object(4, "4");
  b.table({0, 1, 2, 3, 4}, "/Size 5 /Root 1 0 R");
  Loaded strict(b.out);
  EXPECT_EQ(strict.result, GPDF_OK) << body;
  Repaired l(b.out);
  EXPECT_EQ(l.result, GPDF_OK) << body;
  EXPECT_FALSE(l.repaired()) << body;
  const string shown = l.show(3);
  EXPECT_EQ(l.show(4), "4") << body;
  EXPECT_EQ(l.reported(code), true) << body;
  return shown;
}

} // namespace

TEST(Repair, AnUndamagedFileIsNotRepaired) {
  for (const string & file :
      {minimal().out, modern(true).out, three().out}) {
    Repaired l(file);
    ASSERT_EQ(l.result, GPDF_OK);
    for (uint32_t n = 1; n < gpdf_doc_object_limit(l.doc); n++) {
      l.show(n);
    }
    EXPECT_FALSE(l.repaired());
    EXPECT_EQ(l.diagnostics(), 0u);
  }
  EXPECT_FALSE(gpdf_doc_is_repaired(nullptr));
}

TEST(Repair, AChainThatCannotBeReadIsRebuilt) {
  const string good = three().out;
  const size_t xref = good.find("xref\n0 1");
  const string damaged[] = {
      replaced(good, "startxref", "startxrex"),
      replaced(good, "startxref\n" + std::to_string(xref), "startxref\n9"),
      replaced(good, "startxref\n" + std::to_string(xref),
          "startxref\n99999999"),
      replaced(good, "xref\n0 1", "@@@@\n0 1"),
      good.substr(0, xref),
      replaced(good, "trailer\n<<", "trailer\n<</Prev " +
          std::to_string(xref) + " "),
  };
  for (const string & file : damaged) {
    Loaded strict(file);
    EXPECT_NE(strict.result, GPDF_OK) << file;
    Repaired l(file);
    ASSERT_EQ(l.result, GPDF_OK) << file;
    EXPECT_TRUE(l.repaired()) << file;
    EXPECT_TRUE(l.reported(GPDF_DIAG_XREF_REBUILT)) << file;
    EXPECT_EQ(l.show(1), "<</Type /Catalog /Pages 2 0 R>>") << file;
    EXPECT_EQ(l.show(3), "(third)") << file;
    EXPECT_EQ(gpdf_doc_object_limit(l.doc), 4u) << file;
  }
}

TEST(Repair, TheTrailerIsRebuilt) {
  const string good = three().out;
  const size_t xref = good.find("xref\n0 1");
  const auto entry = [](Repaired & l, const char * key) {
    const GPDF_Object * value =
        gpdf_dictionary_find(gpdf_doc_trailer(l.doc), key);
    GPDF_Ref ref = {0, 0};
    return gpdf_object_reference(value, &ref) == GPDF_OK ? ref.number : 0u;
  };
  /* Kept, where a trailer survives. */
  Repaired kept(replaced(good, "startxref", "startxrex"));
  ASSERT_EQ(kept.result, GPDF_OK);
  EXPECT_EQ(entry(kept, "Info"), 3u);
  EXPECT_EQ(entry(kept, "Root"), 1u);
  /* Found again, where it does not. */
  Repaired lost(good.substr(0, xref));
  ASSERT_EQ(lost.result, GPDF_OK);
  EXPECT_EQ(entry(lost, "Root"), 1u);
  EXPECT_EQ(entry(lost, "Info"), 0u);
  /* A root that leads nowhere gives way to the catalog. */
  Repaired wrong(replaced(good, "/Root 1 0 R", "/Root 9 0 R"));
  ASSERT_EQ(wrong.result, GPDF_OK);
  EXPECT_EQ(entry(wrong, "Root"), 1u);
  /* Encryption is not lost with the chain. */
  Repaired locked(replaced(replaced(good, "startxref", "startxrex"),
      "/Info 3 0 R", "/Encrypt 3 0 R"));
  ASSERT_EQ(locked.result, GPDF_OK);
  EXPECT_TRUE(gpdf_doc_is_encrypted(locked.doc));
  /* With no catalog anywhere there is no document. */
  Loaded none(replaced(good.substr(0, xref), "/Catalog", "/Catalof"), nullptr,
      false);
  EXPECT_EQ(none.result, GPDF_ERR_CORRUPT);
  EXPECT_EQ(none.failure.code, GPDF_DIAG_NO_CATALOG);
}

TEST(Repair, TheLastDefinitionCounts) {
  Builder b = minimal();
  b.object(3, "(first)");
  b.object(3, "(second)");
  b.object(4, "4", 2);
  Repaired l(replaced(b.out, "startxref", "startxrex"));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "(second)");
  EXPECT_EQ(l.show(4, 2), "4");
  EXPECT_EQ(l.show(4), "null");
}

TEST(Repair, ObjectStreamsAreRead) {
  for (bool compress : {false, true}) {
    Builder b = modern(compress);
    Repaired l(replaced(b.out, "startxref", "startxrex"));
    ASSERT_EQ(l.result, GPDF_OK);
    EXPECT_EQ(l.show(1), CATALOG);
    EXPECT_EQ(l.show(5), "(five)");
    /* A later definition of its own wins over the one in the stream. */
    Builder later = modern(compress);
    later.object(5, "(newer)");
    Repaired n(replaced(later.out, "startxref", "startxrex"));
    ASSERT_EQ(n.result, GPDF_OK);
    EXPECT_EQ(n.show(5), "(newer)");
  }
}

TEST(Repair, AnObjectThatIsNotWhereItIsSaidToBeIsFound) {
  Builder b = three();
  const string shifted = replaced(b.out, "%PDF-1.7\n", "%PDF-1.7\n%more\n");
  /* The table still starts where it says once `startxref` is corrected. */
  const size_t xref = b.out.find("xref\n0 1");
  const string file = replaced(shifted,
      "startxref\n" + std::to_string(xref),
      "startxref\n" + std::to_string(xref + 6));
  for (bool backwards : {false, true}) {
    Repaired l(file);
    ASSERT_EQ(l.result, GPDF_OK);
    const uint32_t first = backwards ? 3 : 2;
    const uint32_t second = backwards ? 2 : 3;
    l.show(first);
    l.show(second);
    EXPECT_EQ(l.show(2), PAGES);
    EXPECT_EQ(l.show(3), "(third)");
    EXPECT_TRUE(l.repaired());
    EXPECT_TRUE(l.reported(GPDF_DIAG_OBJECT_RELOCATED));
    EXPECT_FALSE(l.reported(GPDF_DIAG_XREF_REBUILT));
  }
}

TEST(Repair, AnObjectThatIsNowhereIsNull) {
  Builder b = three();
  Repaired l(replaced(b.out, "3 0 obj", "3 0 obk"));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_FALSE(l.repaired());
  EXPECT_EQ(l.show(3), "null");
  EXPECT_TRUE(l.repaired());
  EXPECT_TRUE(l.reported(GPDF_DIAG_OBJECT_MISSING));
}

TEST(Repair, ObjectsAfterTheLastStartxrefAreAnUpdateCutOff) {
  Builder b = three();
  b.object(3, "(updated)");
  /* The table and trailer of the update never written. */
  Repaired l(b.out);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "(updated)");
  EXPECT_TRUE(l.repaired());
  Loaded strict(b.out);
  EXPECT_EQ(strict.show(3), "(third)");
  /* A trailer alone says the same. */
  Builder c = three();
  c.out += "xrex\n0 0\ntrailer\n<</Size 4 /Root 1 0 R>>\n";
  Repaired t(c.out);
  EXPECT_TRUE(t.reported(GPDF_DIAG_XREF_REBUILT));
  /* Anything else after the end is left alone. */
  Repaired junk(three().out + "\0\0 trailing 12 0 objects\n"s);
  EXPECT_FALSE(junk.repaired());
}

TEST(Repair, AStreamThatLiesAboutItsLength) {
  const struct {
    const char * body;
    const char * data;
  } cases[] = {
      {"<</Length 1>>\nstream\nabc\nendstream", "abc"},
      {"<</Length 999999>>\nstream\nabc\r\nendstream", "abc"},
      {"<<>>\nstream\nabc\rendstream", "abc"},
      {"<</Length /Three>>\nstream\nabcendstream", "abc"},
      {"<</Length 9 0 R>>\nstream\nabc\n\nendstream", "abc\n"},
      {"<</Length 3 0 R>>\nstream\nabc\nendstream", "abc"},
      {"<</Length 3>>\nstream  \nabc\nendstream", "abc"},
  };
  for (const auto & c : cases) {
    Builder b;
    b.object(1, CATALOG);
    b.object(2, PAGES);
    b.object(3, c.body);
    b.table({0, 1, 2, 3}, "/Size 4 /Root 1 0 R");
    Loaded strict(b.out);
    EXPECT_NE(strict.show(3).find("Corrupt"), string::npos) << c.body;
    Repaired l(b.out);
    const GPDF_Object * object = nullptr;
    ASSERT_EQ(gpdf_doc_resolve(l.doc, {3, 0}, &object), GPDF_OK) << c.body;
    const uint8_t * data = nullptr;
    size_t length = 0;
    ASSERT_EQ(gpdf_stream_data(object, &data, &length), GPDF_OK) << c.body;
    EXPECT_EQ(string((const char *)data, length), c.data) << c.body;
    EXPECT_TRUE(l.repaired()) << c.body;
  }
  /* With no `endstream` there is nothing to recover. */
  Builder b = three();
  b.object(4, "<</Length 99999>>\nstream\nabc");
  b.table({0, 1, 2, 3, 4}, "/Size 5 /Root 1 0 R");
  Repaired l(b.out);
  EXPECT_EQ(l.show(4).find("<<"), string::npos);
}

TEST(Repair, WhatOtherReadersForgive) {
  const auto in = [](const string & value) {
    return "3 0 obj\n" + value + "\nendobj\n";
  };
  EXPECT_EQ(lenient("3 0 obj endobj\n", GPDF_DIAG_UNEXPECTED_TOKEN), "null");
  EXPECT_EQ(
      lenient("3 0 obj 59endobj\n", GPDF_DIAG_UNEXPECTED_TOKEN), "59");
  EXPECT_EQ(lenient(in("<</A tru /B 2>>"), GPDF_DIAG_UNKNOWN_KEYWORD),
      "<</A null /B 2>>");
  EXPECT_EQ(lenient(in("[1 R 2]"), GPDF_DIAG_UNKNOWN_KEYWORD), "[1 null 2]");
  EXPECT_EQ(lenient(in("<</A 1 2 (x) oops /B 3>>"), GPDF_DIAG_KEY_NOT_NAME),
      "<</A 1 /B 3>>");
  EXPECT_EQ(lenient(in("<</A 1 /B>>"), GPDF_DIAG_UNEXPECTED_TOKEN),
      "<</A 1>>");
  EXPECT_EQ(lenient(in("[1 > 2 ) 3 >> 4]"), GPDF_DIAG_UNEXPECTED_TOKEN),
      "[1 2 3 4]");
  EXPECT_EQ(lenient(in("<</A 1 ] /B 2>>"), GPDF_DIAG_UNEXPECTED_TOKEN),
      "<</A 1 /B 2>>");
}

TEST(Repair, WhatIsNotForgiven) {
  for (const char * body : {"<</A 1 endobj", "[1 2 obj]", "<<[1] 2>>",
           "(open", "[1 stream]"}) {
    Builder b;
    b.object(1, CATALOG);
    b.object(2, PAGES);
    b.object(3, body);
    b.table({0, 1, 2, 3}, "/Size 4 /Root 1 0 R");
    Repaired l(b.out);
    ASSERT_EQ(l.result, GPDF_OK) << body;
    EXPECT_NE(l.show(3).find("Corrupt"), string::npos) << body;
    /* Asked again it answers alike. */
    EXPECT_NE(l.show(3).find("Corrupt"), string::npos) << body;
  }
}

TEST(Repair, EntriesAtOrAboveSizeAreKept) {
  Builder b = three();
  Repaired l(replaced(b.out, "/Size 4", "/Size 3"));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "(third)");
  EXPECT_TRUE(l.repaired());
  EXPECT_TRUE(l.reported(GPDF_DIAG_XREF_BEYOND_SIZE));
}

TEST(Repair, AHeaderThatIsMissing) {
  const string good = three().out;
  Repaired l("     " + good.substr(5));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_TRUE(l.repaired());
  EXPECT_EQ(l.show(3), "(third)");
  unsigned major = 9;
  unsigned minor = 9;
  EXPECT_EQ(gpdf_doc_header_version(l.doc, &major, &minor), GPDF_OK);
  EXPECT_EQ(major + minor, 0u);
  /* Bytes that repair makes nothing of are not a PDF. */
  for (const string & other : {string("just some text"), string(""),
           string("1 0 obj 5 endobj")}) {
    Loaded n(other, nullptr, false);
    EXPECT_EQ(n.result, GPDF_ERR_FORMAT) << other;
    EXPECT_EQ(n.failure.code, GPDF_DIAG_NOT_PDF) << other;
  }
}

TEST(Repair, ACatalogWrittenInTheTrailer) {
  const string good = three().out;
  const string file =
      replaced(good, "/Root 1 0 R", "/Root <</Pages 2 0 R>>");
  EXPECT_EQ(Loaded(file).result, GPDF_ERR_CORRUPT);
  Repaired l(file);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_TRUE(l.repaired());
}

TEST(Repair, TheScanIsBounded) {
  const string file = replaced(three().out, "startxref", "startxrex");
  GPDF_Limits l = defaults();
  l.max_repair_scan_bytes = file.size();
  EXPECT_EQ(Repaired(file, &l).result, GPDF_OK);
  l.max_repair_scan_bytes--;
  Repaired over(file, &l);
  EXPECT_EQ(over.result, GPDF_ERR_LIMIT);
  EXPECT_EQ(over.failure.code, GPDF_DIAG_LIMIT_REPAIR);
  /* The limits on what a scan finds hold too. */
  l = defaults();
  l.max_objects = 2;
  EXPECT_EQ(Repaired(file, &l).result, GPDF_ERR_LIMIT);
  l = defaults();
  l.max_object_stream_entries = 2;
  Repaired stream(replaced(modern().out, "startxref", "startxrex"), &l);
  EXPECT_EQ(stream.result, GPDF_ERR_LIMIT);
  EXPECT_EQ(stream.failure.code, GPDF_DIAG_LIMIT_OBJECT_STREAM);
}

TEST(Repair, BrokenObjectsAreNotReadWithoutEnd) {
  /* Each would be read to the end of the file. */
  for (unsigned count : {20u, 4000u}) {
    Builder b = minimal();
    for (unsigned n = 3; n < count; n++) {
      b.out += std::to_string(n) + " 0 obj <\n";
    }
    b.out += "%" + string(1000, '-') + "\n";
    for (unsigned n = 3; n < count; n++) {
      b.out += std::to_string(n) + " 0 obj (\n";
    }
    b.object(count, "(last)");
    Repaired l(replaced(b.out, "startxref", "startxrex"));
    if (count == 20) {
      ASSERT_EQ(l.result, GPDF_OK);
      EXPECT_EQ(l.show(count), "(last)");
    } else {
      EXPECT_EQ(l.result, GPDF_ERR_LIMIT);
      EXPECT_EQ(l.failure.code, GPDF_DIAG_LIMIT_REPAIR);
    }
  }
}

TEST(Repair, AChainOfFailingStreamsIsNotReadOverAndOver) {
  /* Each needs the next one's length, and none has an end. */
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  std::vector<unsigned> numbers = {0, 1, 2};
  for (unsigned n = 3; n < 33; n++) {
    b.object(n, "<</Length " + std::to_string(n + 1) + " 0 R>>\nstream\nx");
    numbers.push_back(n);
  }
  b.table(numbers, "/Size 33 /Root 1 0 R");
  Reader reader{b.out, b.out.size()};
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  ASSERT_EQ(gpdf_source_create_callbacks(nullptr, Reader::read, &reader,
                reader.bytes.size(), &source),
      GPDF_OK);
  ASSERT_EQ(gpdf_doc_load(nullptr, source, nullptr, &doc), GPDF_OK);
  const GPDF_Object * object = nullptr;
  reader.calls = 0;
  EXPECT_EQ(gpdf_doc_resolve(doc, {3, 0}, &object), GPDF_ERR_CORRUPT);
  EXPECT_LE(reader.calls, 200);
  reader.calls = 0;
  EXPECT_EQ(gpdf_doc_resolve(doc, {3, 0}, &object), GPDF_ERR_CORRUPT);
  EXPECT_EQ(reader.calls, 0);
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
}

TEST(Source, WhatIsReadForNothingIsBoundedOverAllObjects) {
  /* Every one of them runs on to the end of the file. */
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  std::vector<unsigned> numbers = {0, 1, 2};
  for (unsigned n = 3; n < 43; n++) {
    b.object(n, "(");
    numbers.push_back(n);
  }
  b.object(43, "(" + string(200000, 'x') + ")");
  numbers.push_back(43);
  b.table(numbers, "/Size 44 /Root 1 0 R");

  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_reread_bytes = 0;
  GPDF_LoadOptions options = {};
  options.limits = &limits;
  options.strict = true;
  for (bool memory : {false, true}) {
    Reader reader{b.out, b.out.size()};
    reader.most = b.out.size();
    GPDF_Source * source = nullptr;
    GPDF_Doc * doc = nullptr;
    ASSERT_EQ(memory ? gpdf_source_create_memory(nullptr, reader.bytes.data(),
                           reader.bytes.size(), &source)
                     : gpdf_source_create_callbacks(nullptr, Reader::read,
                           &reader, reader.bytes.size(), &source),
        GPDF_OK);
    ASSERT_EQ(gpdf_doc_load(nullptr, source, &options, &doc), GPDF_OK);
    const GPDF_Object * object = nullptr;
    reader.given = 0;
    size_t corrupt = 0;
    size_t refused = 0;
    for (uint32_t n = 3; n < 43; n++) {
      GPDF_Result result = gpdf_doc_resolve(doc, {n, 0}, &object);
      corrupt += result == GPDF_ERR_CORRUPT;
      refused += result == GPDF_ERR_LIMIT;
      EXPECT_TRUE(result == GPDF_ERR_CORRUPT || result == GPDF_ERR_LIMIT);
    }
    EXPECT_GE(corrupt, 1u);
    EXPECT_GE(refused, 30u);
    EXPECT_LT(reader.given, 5 * reader.bytes.size());
    /* What the first few kilobytes hold is still read, and what is larger
     * is not. */
    EXPECT_EQ(gpdf_doc_resolve(doc, {1, 0}, &object), GPDF_OK);
    EXPECT_EQ(gpdf_doc_resolve(doc, {43, 0}, &object), GPDF_ERR_LIMIT);
    /* A trim counts from zero again. */
    ASSERT_EQ(gpdf_doc_trim(doc), GPDF_OK);
    EXPECT_EQ(gpdf_doc_resolve(doc, {43, 0}, &object), GPDF_OK);
    gpdf_doc_free(doc);
    gpdf_source_destroy(source);
  }
}

TEST(Source, CallbacksGiveWhatMemoryGives) {
  for (const string & file : {large(), modern(true).out, minimal().out}) {
    GPDF_Source * memory = nullptr;
    GPDF_Source * callbacks = nullptr;
    Reader reader{file};
    ASSERT_EQ(gpdf_source_create_memory(
                  nullptr, file.data(), file.size(), &memory),
        GPDF_OK);
    ASSERT_EQ(gpdf_source_create_callbacks(nullptr, Reader::read, &reader,
                  file.size(), &callbacks),
        GPDF_OK);
    EXPECT_EQ(gpdf_source_size(callbacks), file.size());
    string a;
    string b;
    ASSERT_EQ(walk(memory, nullptr, &a), GPDF_OK);
    ASSERT_EQ(walk(callbacks, nullptr, &b), GPDF_OK);
    EXPECT_EQ(a, b);
    gpdf_source_destroy(memory);
    gpdf_source_destroy(callbacks);
  }
}

TEST(Source, AWindowDoesNotCutWhatItHolds) {
  /* Both read through windows, so agreeing would not be enough. */
  Loaded l(large());
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_NE(l.show(40).find("stream\nabc\nendstream"), string::npos);
  EXPECT_EQ(l.show(39), "(" + string(4096 - 20 - 39, 'w') + ")");
  EXPECT_EQ(l.show(3), "(" + string(9000, 'y') + ")");
}

TEST(Source, AFailureTheWindowDidNotCauseIsNotReadAgain) {
  /* Streams whose lengths are each other, none an integer; then padding that
   * makes a larger window possible at every step. */
  Builder b;
  b.object(1, CATALOG);
  b.object(2, PAGES);
  std::vector<unsigned> numbers = {0, 1, 2};
  for (unsigned n = 3; n < 9; n++) {
    b.object(n, "<</Length " + std::to_string(n + 1) +
            " 0 R>>\nstream\nx\nendstream");
    numbers.push_back(n);
  }
  b.object(9, "<</Length 9 0 R>>\nstream\nx\nendstream");
  b.object(10, "<</Bad tru>>");
  b.out += "%" + string(100000, '-') + "\n";
  numbers.push_back(9);
  numbers.push_back(10);
  b.table(numbers, "/Size 11 /Root 1 0 R");
  Reader reader{b.out, b.out.size()};
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  ASSERT_EQ(gpdf_source_create_callbacks(nullptr, Reader::read, &reader,
                reader.bytes.size(), &source),
      GPDF_OK);
  GPDF_LoadOptions strict = {};
  strict.strict = true;
  ASSERT_EQ(gpdf_doc_load(nullptr, source, &strict, &doc), GPDF_OK);
  const struct {
    uint32_t number;
    long most; /* Reads it may take. */
  } cases[] = {{9, 1}, {3, 7}, {10, 1}};
  for (const auto & c : cases) {
    const GPDF_Object * object = nullptr;
    reader.calls = 0;
    EXPECT_EQ(gpdf_doc_resolve(doc, {c.number, 0}, &object), GPDF_ERR_CORRUPT)
        << c.number;
    EXPECT_LE(reader.calls, c.most) << c.number;
  }
  gpdf_doc_free(doc);
  gpdf_source_destroy(source);
}

TEST(Source, AFailedReadIsPassedOn) {
  Reader reader{modern(true).out, 64};
  GPDF_Source * source = nullptr;
  ASSERT_EQ(gpdf_source_create_callbacks(nullptr, Reader::read, &reader,
                reader.bytes.size(), &source),
      GPDF_OK);
  ASSERT_EQ(walk(source, nullptr, nullptr), GPDF_OK);
  const long calls = reader.calls;
  for (long i = 0; i < calls; i++) {
    reader.calls = 0;
    reader.fail_at = i;
    EXPECT_EQ(walk(source, nullptr, nullptr), GPDF_ERR_IO) << "read " << i;
  }
  /* A read that gives nothing before the end. */
  reader.fail_at = -1;
  reader.most = 0;
  EXPECT_EQ(walk(source, nullptr, nullptr), GPDF_ERR_IO);
  gpdf_source_destroy(source);
}

TEST(Arguments, AreChecked) {
  GPDF_Source * source = nullptr;
  GPDF_Doc * doc = nullptr;
  EXPECT_EQ(gpdf_source_create_memory(nullptr, nullptr, 1, &source),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_source_create_memory(nullptr, "", 0, nullptr),
      GPDF_ERR_INVALID);
  EXPECT_EQ(
      gpdf_source_create_callbacks(nullptr, nullptr, nullptr, 0, &source),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_load(nullptr, nullptr, nullptr, &doc), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_source_size(nullptr), 0u);
  GPDF_Entry e;
  const GPDF_Object * object = nullptr;
  unsigned v = 0;
  EXPECT_EQ(gpdf_doc_entry(nullptr, 0, &e), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_resolve(nullptr, {1, 0}, &object), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_get(nullptr, nullptr, &object), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_dictionary_get(nullptr, nullptr, "a", &object),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_header_version(nullptr, &v, &v), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_trim(nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_trailer(nullptr), nullptr);
  EXPECT_EQ(gpdf_doc_diagnostics(nullptr), nullptr);
  EXPECT_FALSE(gpdf_doc_is_encrypted(nullptr));
  EXPECT_EQ(gpdf_doc_object_limit(nullptr), 0u);
  EXPECT_EQ(gpdf_doc_cached_bytes(nullptr), 0u);
  gpdf_doc_free(nullptr);
  gpdf_source_destroy(nullptr);
}

namespace {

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

} // namespace

TEST(AllocationFailure, EveryOneIsReportedAndNothingLeaks) {
  const string lost = replaced(modern(true).out, "startxref", "startxrex");
  const string moved = replaced(three().out, "3 0 obj", " 3 0 obj");
  const string cut = three().out.substr(0, three().out.find("xref"));
  for (const string & file :
      {modern(true).out, minimal().out, lost, moved, cut}) {
    Reader reader{file, 4096};
    for (bool callbacks : {false, true}) {
      auto run = [&](Failing & f) {
        GPDF_Source * source = nullptr;
        GPDF_Result result = callbacks
            ? gpdf_source_create_callbacks(&f.allocator, Reader::read, &reader,
                  file.size(), &source)
            : gpdf_source_create_memory(
                  &f.allocator, file.data(), file.size(), &source);
        if (result == GPDF_OK) {
          result = walk(source, &f.allocator, nullptr);
        }
        gpdf_source_destroy(source);
        return result;
      };
      Failing clean;
      ASSERT_EQ(run(clean), GPDF_OK);
      EXPECT_EQ(clean.live, 0);
      for (long i = 0; i < clean.calls; i++) {
        Failing f;
        f.fail_at = i;
        const GPDF_Result result = run(f);
        /* A diagnostic that cannot be stored is dropped, not a failure. */
        EXPECT_TRUE(result == GPDF_ERR_OOM || result == GPDF_OK)
            << "allocation " << i << ": " << gpdf_result_string(result);
        EXPECT_EQ(f.live, 0) << "allocation " << i;
      }
    }
  }
}

TEST(Doc, NamesTheAllocatorThatReleasesWhatItGives) {
  EXPECT_EQ(gpdf_doc_allocator(nullptr), nullptr);
  GPDF_Doc * doc = nullptr;
  ASSERT_EQ(gpdf_doc_create(nullptr, &doc), GPDF_OK);
  EXPECT_EQ(gpdf_doc_allocator(doc), gpdf_allocator_default());
  gpdf_doc_free(doc);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

/* ---- Repair and deleted objects ---------------------------------------- */

/* three(), then an update that lists object 3 free at a generation. */
string updated(unsigned generation) {
  Builder b = three();
  const size_t at = b.out.size();
  b.out += "xref\n0 1\n" + Builder::entry(3, 65535, 'f') + "3 1\n" +
      Builder::entry(0, generation, 'f') + "trailer\n<</Size 4 /Root 1 0 R>>\n";
  b.startxref(at);
  return b.out;
}

TEST(Repair, WhatAnUpdateDeletedStaysDeleted) {
  for (unsigned generation : {0u, 1u, 2u, 65535u}) {
    Repaired damaged(replaced(replaced(updated(generation), "startxref",
                                  "startxrex"),
        "startxref", "startxrex"));
    ASSERT_EQ(damaged.result, GPDF_OK) << generation;
    EXPECT_EQ(damaged.show(3), generation == 1 ? "null" : "(third)")
        << generation;
    EXPECT_EQ(gpdf_doc_object_limit(damaged.doc), 4u);
  }
}

TEST(Repair, ADefinitionAfterTheDeletionStands) {
  Builder b;
  b.out = updated(1);
  b.object(3, "(again)");
  Repaired l(replaced(replaced(b.out, "startxref", "startxrex"), "startxref",
      "startxrex"));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "(again)");
}

TEST(Repair, ADeletionInACrossReferenceStream) {
  Builder b = three();
  const string rows = row(0, 0, 65535) + row(0, 0, 1);
  b.stream(4, "/Type /XRef /W [1 4 2] /Index [0 1 3 1] /Size 5 /Root 1 0 R",
      rows);
  Repaired l(replaced(b.out, "startxref", "startxrex"));
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(l.show(3), "null");
  EXPECT_NE(l.show(1).find("/Catalog"), string::npos);
}

TEST(Repair, ACatalogThatSaysNoTypeIsKnownByItsPageTree) {
  Builder b;
  b.object(1, "<</Pages 2 0 R>>");
  b.object(2, PAGES);
  /* Neither is one: a type of its own, and no page tree behind it. */
  b.object(3, "<</Type /Other /Pages 2 0 R>>");
  b.object(4, "<</Pages 3 0 R>>");
  Repaired l(b.out);
  ASSERT_EQ(l.result, GPDF_OK);
  const GPDF_Object * root =
      gpdf_dictionary_find(gpdf_doc_trailer(l.doc), "Root");
  ASSERT_NE(root, nullptr);
  GPDF_Ref ref = {};
  ASSERT_EQ(gpdf_object_reference(root, &ref), GPDF_OK);
  EXPECT_EQ(ref.number, 1u);
}
