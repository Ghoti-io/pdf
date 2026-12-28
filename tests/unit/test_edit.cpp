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
 * Changing a document, and saving the changes by appending them.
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

const string CATALOG = "<</Type /Catalog /Pages 2 0 R>>";
const string PAGES = "<</Type /Pages /Kids [] /Count 0>>";

GPDF_SaveOptions appending() {
  GPDF_SaveOptions options = {};
  options.mode = GPDF_SAVE_APPEND;
  return options;
}

/** An arena and what is made in it. */
struct Make {
  GPDF_Arena * arena = nullptr;
  Make() { EXPECT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK); }
  Make(const Make &) = delete;
  ~Make() { gpdf_arena_destroy(arena); }

  const GPDF_Object * operator()(const string & text) {
    GPDF_Parsed parsed = {};
    EXPECT_EQ(gpdf_object_parse(
                  arena, text.data(), text.size(), nullptr, &parsed),
        GPDF_OK)
        << text;
    return parsed.object;
  }
};

string dumped(const GPDF_Object * object) {
  char * text = nullptr;
  size_t length = 0;
  EXPECT_EQ(gpdf_object_dump(nullptr, object, &text, &length), GPDF_OK);
  string out(text ? text : "", length);
  free(text);
  return out;
}

string resolved(Loaded & l, uint32_t number, uint16_t generation = 0) {
  const GPDF_Object * object = nullptr;
  GPDF_Ref ref = {number, generation};
  GPDF_Result r = gpdf_doc_resolve(l.doc, ref, &object);
  return r == GPDF_OK ? dumped(object) : refused(r);
}

/**
 * Save by appending and hold the result to what that promises: the source is
 * its beginning, it loads strictly, and it holds what the document holds.
 */
string appended(Loaded & l) {
  const GPDF_SaveOptions options = appending();
  const string out = saved(l, &options);
  EXPECT_EQ(out.substr(0, l.bytes.size()), l.bytes);
  Loaded back(out, true);
  EXPECT_EQ(back.result, GPDF_OK) << out.substr(l.bytes.size());
  if (back.result == GPDF_OK) {
    uint32_t at = 0;
    const char * why = gpdf_same_graph(l.doc, back.doc, &at);
    EXPECT_EQ(why, nullptr) << why << " at " << at;
    EXPECT_EQ(gpdf_diagnostics_count(gpdf_doc_diagnostics(back.doc)), 0u);
    EXPECT_FALSE(gpdf_doc_is_repaired(back.doc));
  }
  EXPECT_EQ(saved(l, &options), out);
  return out;
}

/** The same objects, with a cross-reference stream and an object stream. */
string streamed(const std::vector<string> & objects) {
  Loaded l(file(objects));
  GPDF_SaveOptions options = {};
  options.mode = GPDF_SAVE_REWRITE;
  options.structure = GPDF_STRUCTURE_STREAMS;
  return saved(l, &options);
}

string three() {
  return file({CATALOG, PAGES, "(three)"}, " /ID [(first) (second)] /X /Kept");
}

/* ---- The change set ----------------------------------------------------- */

TEST(Edit, ChangesAreSeenAndTheSourceIsNot) {
  Loaded l(three());
  Make make;
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
  ASSERT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("[1 (two) /Three 4 0 R]")),
      GPDF_OK);
  EXPECT_TRUE(gpdf_doc_is_changed(l.doc));
  GPDF_Ref added = {};
  ASSERT_EQ(gpdf_doc_add(l.doc, make("<</A <</B [(c) 1.5]>>>>"), &added),
      GPDF_OK);
  EXPECT_EQ(added.number, 4u);
  EXPECT_EQ(added.generation, 0u);
  EXPECT_EQ(gpdf_doc_object_limit(l.doc), 5u);
  /* The copy does not lean on where it came from. */
  gpdf_arena_destroy(make.arena);
  ASSERT_EQ(gpdf_arena_create(nullptr, &make.arena), GPDF_OK);
  ASSERT_EQ(gpdf_doc_trim(l.doc), GPDF_OK);
  EXPECT_EQ(resolved(l, 3), dumped(make("[1 (two) /Three 4 0 R]")));
  EXPECT_EQ(resolved(l, 4), dumped(make("<</A <</B [(c) 1.5]>>>>")));
  EXPECT_EQ(l.bytes, three());

  /* The file still has 3 where it was, and nothing for 4. */
  GPDF_Entry entry = {};
  ASSERT_EQ(gpdf_doc_entry(l.doc, 3, &entry), GPDF_OK);
  EXPECT_EQ(entry.kind, GPDF_ENTRY_OFFSET);
  ASSERT_EQ(gpdf_doc_entry(l.doc, 4, &entry), GPDF_OK);
  EXPECT_EQ(entry.kind, GPDF_ENTRY_FREE);

  ASSERT_EQ(gpdf_doc_delete(l.doc, {3, 0}), GPDF_OK);
  EXPECT_EQ(resolved(l, 3), "null");
  EXPECT_EQ(gpdf_doc_delete(l.doc, {3, 0}), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("1")), GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_doc_delete(l.doc, added), GPDF_OK);
  EXPECT_EQ(resolved(l, 4), "null");
}

TEST(Edit, OnlyWhatIsNamedCanBeChanged) {
  Loaded l(three());
  Make make;
  EXPECT_EQ(gpdf_doc_set(l.doc, {9, 0}, make("1")), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set(l.doc, {0, 0}, make("1")), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set(l.doc, {3, 1}, make("1")), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_delete(l.doc, {9, 0}), GPDF_ERR_INVALID);
  const GPDF_Ref nothing = {9, 0};
  EXPECT_EQ(gpdf_doc_set_info(l.doc, &nothing), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set(nullptr, {3, 0}, make("1")), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set(l.doc, {3, 0}, nullptr), GPDF_ERR_INVALID);
  GPDF_Ref ref = {};
  EXPECT_EQ(gpdf_doc_add(l.doc, nullptr, &ref), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_add(l.doc, make("1"), nullptr), GPDF_ERR_INVALID);
  EXPECT_FALSE(gpdf_doc_is_changed(l.doc));
  EXPECT_FALSE(gpdf_doc_is_changed(nullptr));

  Loaded encrypted(file({CATALOG, PAGES, "<</Filter /Standard>>"},
      " /Encrypt 3 0 R"));
  ASSERT_EQ(encrypted.result, GPDF_OK);
  EXPECT_EQ(gpdf_doc_set(encrypted.doc, {1, 0}, make("1")),
      GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_add(encrypted.doc, make("1"), &ref),
      GPDF_ERR_UNSUPPORTED);
}

TEST(Edit, AStreamThatKeepsObjectsChangesAndTheyStay) {
  const char * catalog = nullptr;
  const string source = streamed(
      {"<</Type /Catalog /Pages 2 0 R /Extra 3 0 R /More 4 0 R>>", PAGES,
          "(kept)", "(gone)"});
  catalog = "<</Type /Catalog /Pages 2 0 R /Extra 3 0 R /More 4 0 R>>";
  for (bool deleted : {false, true}) {
    Loaded packed(source);
    ASSERT_EQ(packed.result, GPDF_OK);
    Make make;
    GPDF_Entry entry = {};
    ASSERT_EQ(gpdf_doc_entry(packed.doc, 3, &entry), GPDF_OK);
    ASSERT_EQ(entry.kind, GPDF_ENTRY_COMPRESSED);
    const GPDF_Ref holder = {entry.stream, 0};
    /* One of them already changed keeps its change. */
    const char * pages = "<</Type /Pages /Kids [] /Count 0 /Now 1>>";
    ASSERT_EQ(gpdf_doc_set(packed.doc, {2, 0}, make(pages)), GPDF_OK);
    /* One deleted stays deleted, and is not made an object that is null. */
    ASSERT_EQ(gpdf_doc_delete(packed.doc, {4, 0}), GPDF_OK);
    if (deleted) {
      ASSERT_EQ(gpdf_doc_delete(packed.doc, holder), GPDF_OK);
    }
    else {
      ASSERT_EQ(gpdf_doc_set(packed.doc, holder, make("(other)")), GPDF_OK);
    }
    const string out = appended(packed);
    Loaded back(out, true);
    ASSERT_EQ(back.result, GPDF_OK);
    EXPECT_EQ(resolved(back, holder.number), deleted ? "null" : "(other)");
    EXPECT_EQ(resolved(back, 1), dumped(make(catalog)));
    EXPECT_EQ(resolved(back, 2), dumped(make(pages)));
    EXPECT_EQ(resolved(back, 3), "(kept)");
    ASSERT_EQ(gpdf_doc_entry(back.doc, 4, &entry), GPDF_OK);
    EXPECT_EQ(entry.kind, GPDF_ENTRY_FREE);
    ASSERT_EQ(gpdf_doc_entry(back.doc, 3, &entry), GPDF_OK);
    EXPECT_EQ(entry.kind, GPDF_ENTRY_OFFSET);
  }
}

TEST(Edit, NestingIsBounded) {
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_nesting = 4;
  Loaded l(three(), false, &limits);
  ASSERT_EQ(l.result, GPDF_OK);
  Make make;
  EXPECT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("[[[[1]]]]")), GPDF_OK);
  EXPECT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("[[[[[1]]]]]")), GPDF_ERR_LIMIT);
  EXPECT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("<</A [[[<<>>]]]>>")),
      GPDF_ERR_LIMIT);
  EXPECT_EQ(resolved(l, 3), dumped(make("[[[[1]]]]")));
}

TEST(Edit, ANewNumberIsAboveEveryOldOneAndTheSize) {
  string source = file({CATALOG, PAGES});
  const size_t at = source.find("/Size 3");
  source.replace(at, 7, "/Size 9");
  Loaded l(source);
  ASSERT_EQ(l.result, GPDF_OK);
  Make make;
  GPDF_Ref a = {};
  GPDF_Ref b = {};
  ASSERT_EQ(gpdf_doc_add(l.doc, make("(a)"), &a), GPDF_OK);
  ASSERT_EQ(gpdf_doc_add(l.doc, make("(b)"), &b), GPDF_OK);
  EXPECT_EQ(a.number, 9u);
  EXPECT_EQ(b.number, 10u);

  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_objects = 3;
  Loaded full(file({CATALOG, PAGES}), false, &limits);
  ASSERT_EQ(full.result, GPDF_OK);
  EXPECT_EQ(gpdf_doc_add(full.doc, make("1"), &a), GPDF_ERR_LIMIT);
}

TEST(Edit, ANewNumberIsOneNothingRefersTo) {
  /* 9 is missing from the page tree, 11 from the trailer, and 13 from inside an
   * array of a stream's dictionary. */
  const string source = file(
      {CATALOG, "<</Type /Pages /Kids [3 0 R 9 0 R] /Count 1>>",
          "<</Type /Page /Parent 2 0 R>>",
          "<</Deep [<</A 13 0 R>>] /Length 1>>\nstream\nx\nendstream",
          "(" + string(20000, 'z') + ")"},
      "/Extra 11 0 R");
  Make make;
  for (uint64_t cache : {uint64_t(0), uint64_t(64)}) {
    GPDF_Limits limits;
    gpdf_limits_default(&limits);
    if (cache) {
      limits.max_cache_bytes = 1u << 14;
    }
    Loaded l(source, false, &limits);
    ASSERT_EQ(l.result, GPDF_OK);
    const GPDF_Object * held = nullptr;
    ASSERT_EQ(gpdf_doc_resolve(l.doc, {3, 0}, &held), GPDF_OK);
    const uint64_t bytes = gpdf_doc_cached_bytes(l.doc);
    GPDF_Ref added = {};
    ASSERT_EQ(gpdf_doc_add(l.doc, make("<</Type /Annot>>"), &added), GPDF_OK);
    EXPECT_EQ(added.number, 14u);
    /* Nothing was kept of the reading, and what was held stands. */
    EXPECT_EQ(gpdf_doc_cached_bytes(l.doc), bytes);
    EXPECT_EQ(gpdf_object_type(held), GPDF_OBJECT_DICTIONARY);
    EXPECT_FALSE(gpdf_doc_is_repaired(l.doc));
    /* What was not held before is read now. */
    ASSERT_EQ(gpdf_doc_resolve(l.doc, {5, 0}, &held), GPDF_OK);
    EXPECT_GT(gpdf_doc_cached_bytes(l.doc), bytes);
  }

  /* The trailer alone. */
  Loaded l(file({CATALOG, PAGES}, "/Extra 30 0 R"));
  GPDF_Ref added = {};
  ASSERT_EQ(gpdf_doc_add(l.doc, make("1"), &added), GPDF_OK);
  EXPECT_EQ(added.number, 31u);
}

TEST(Edit, ManyObjectsCanBeAdded) {
  Loaded l(three());
  Make make;
  for (int i = 0; i < 300; i++) {
    GPDF_Ref added = {};
    ASSERT_EQ(gpdf_doc_add(l.doc, make(std::to_string(i)), &added), GPDF_OK);
    ASSERT_EQ(added.number, static_cast<uint32_t>(4 + i));
  }
  EXPECT_EQ(resolved(l, 4), "0");
  EXPECT_EQ(resolved(l, 303), "299");
  Loaded back(appended(l), true);
  EXPECT_EQ(resolved(back, 303), "299");
}

TEST(Edit, TheInformationDictionaryCanBeSetAndCleared) {
  Loaded l(three());
  Make make;
  GPDF_Ref info = {};
  ASSERT_EQ(gpdf_doc_add(l.doc, make("<</Title (t)>>"), &info), GPDF_OK);
  ASSERT_EQ(gpdf_doc_set_info(l.doc, &info), GPDF_OK);
  EXPECT_NE(dumped(gpdf_doc_trailer(l.doc)).find("/Info 4 0 R"), string::npos);
  EXPECT_NE(dumped(gpdf_doc_trailer(l.doc)).find("/Root 1 0 R"), string::npos);
  string out = appended(l);
  EXPECT_NE(out.find("/Info 4 0 R", l.bytes.size()), string::npos);

  Loaded with(out);
  ASSERT_EQ(gpdf_doc_set_info(with.doc, nullptr), GPDF_OK);
  EXPECT_TRUE(gpdf_doc_is_changed(with.doc));
  EXPECT_EQ(gpdf_dictionary_find(gpdf_doc_trailer(with.doc), "Info"), nullptr);
  out = appended(with);
  EXPECT_EQ(out.find("/Info", with.bytes.size()), string::npos);
}

TEST(Edit, WhatWasReadAboutPagesIsReadAgain) {
  Loaded l(file({CATALOG, "<</Type /Pages /Kids [3 0 R] /Count 1>>",
      "<</Type /Page /Parent 2 0 R>>"}));
  ASSERT_EQ(l.result, GPDF_OK);
  size_t count = 0;
  ASSERT_EQ(gpdf_doc_page_count(l.doc, &count), GPDF_OK);
  EXPECT_EQ(count, 1u);
  Make make;
  ASSERT_EQ(gpdf_doc_set(l.doc, {2, 0}, make(PAGES)), GPDF_OK);
  ASSERT_EQ(gpdf_doc_page_count(l.doc, &count), GPDF_OK);
  EXPECT_EQ(count, 0u);
}

TEST(Edit, AnIndirectLengthIsReadAsTheFileHasIt) {
  Loaded l(file({CATALOG, PAGES,
      "<</Length 4 0 R>>\nstream\nendstream inside\nendstream", "16"}));
  Make make;
  ASSERT_EQ(gpdf_doc_set(l.doc, {4, 0}, make("2")), GPDF_OK);
  const GPDF_Object * object = nullptr;
  ASSERT_EQ(gpdf_doc_resolve(l.doc, {3, 0}, &object), GPDF_OK);
  const uint8_t * data = nullptr;
  size_t length = 0;
  ASSERT_EQ(gpdf_stream_data(object, &data, &length), GPDF_OK);
  EXPECT_EQ(length, 16u);
}

TEST(Edit, AReferenceMustGiveTheGeneration) {
  /* For the public call and for the reader's own: an indirect length. */
  Loaded l(file({CATALOG, PAGES,
                "<</Length 4 1 R>>\nstream\nabc\nendstream", "3"}),
      true);
  ASSERT_EQ(l.result, GPDF_OK);
  EXPECT_EQ(resolved(l, 4, 1), "null");
  EXPECT_EQ(resolved(l, 3), refused(GPDF_ERR_CORRUPT));
}

/* ---- Appending ---------------------------------------------------------- */

TEST(Append, NothingChangedIsTheSameBytes) {
  for (const string & source : {three(), streamed({CATALOG, PAGES})}) {
    Loaded l(source);
    ASSERT_EQ(l.result, GPDF_OK);
    const GPDF_SaveOptions options = appending();
    EXPECT_EQ(saved(l, &options), source);
  }
}

TEST(Append, ATableForAFileWithATable) {
  Loaded l(three());
  Make make;
  GPDF_Ref added = {};
  ASSERT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("(changed)")), GPDF_OK);
  ASSERT_EQ(gpdf_doc_add(l.doc, make("[3 0 R 9 0 R]"), &added), GPDF_OK);
  ASSERT_EQ(gpdf_doc_set(l.doc, {1, 0},
                make("<</Type /Catalog /Pages 2 0 R /A 4 0 R>>")),
      GPDF_OK);
  const string out = appended(l);
  const string tail = out.substr(l.bytes.size());
  const size_t old = l.bytes.find("xref\n");
  EXPECT_NE(tail.find("xref\n1 1\n"), string::npos) << tail;
  EXPECT_NE(tail.find("\n3 2\n"), string::npos) << tail;
  EXPECT_EQ(tail.find("0000000000"), string::npos) << "nothing was freed";
  EXPECT_NE(tail.find("/Size 5/Prev " + std::to_string(old) + "/Root"),
      string::npos)
      << tail;
  EXPECT_NE(tail.find("/X /Kept"), string::npos) << tail;
  EXPECT_NE(tail.find("/ID [(first)"), string::npos) << tail;
  EXPECT_EQ(tail.find("(second)"), string::npos) << tail;
  /* A reference to nothing stays one: nothing is numbered again. */
  EXPECT_NE(tail.find("4 0 obj\n[3 0 R 9 0 R]\nendobj\n"), string::npos)
      << tail;
  EXPECT_EQ(tail.find("2 0 obj"), string::npos) << tail;
}

TEST(Append, AStreamForAFileWithAStream) {
  Loaded l(streamed({CATALOG, PAGES}));
  ASSERT_EQ(l.result, GPDF_OK);
  Make make;
  GPDF_Ref added = {};
  ASSERT_EQ(gpdf_doc_add(l.doc, make("(new)"), &added), GPDF_OK);
  ASSERT_EQ(gpdf_doc_delete(l.doc, {2, 0}), GPDF_OK);
  const string out = appended(l);
  const string tail = out.substr(l.bytes.size());
  EXPECT_EQ(tail.find("trailer"), string::npos) << tail;
  EXPECT_NE(tail.find("/Type /XRef"), string::npos) << tail;
  EXPECT_NE(tail.find("/Prev "), string::npos) << tail;
  Loaded back(out, true);
  ASSERT_EQ(back.result, GPDF_OK);
  EXPECT_EQ(resolved(back, 2), "null");
  EXPECT_EQ(resolved(back, added.number), "(new)");

  /* And again on top of that. */
  ASSERT_EQ(gpdf_doc_set(back.doc, added, make("(newer)")), GPDF_OK);
  const string twice = appended(back);
  Loaded last(twice, true);
  EXPECT_EQ(resolved(last, added.number), "(newer)");
}

TEST(Append, DeletedObjectsAreListedFree) {
  Loaded l(file({CATALOG, PAGES, "(three)", "(four)", "(five)"}));
  Make make;
  GPDF_Ref added = {};
  ASSERT_EQ(gpdf_doc_delete(l.doc, {3, 0}), GPDF_OK);
  ASSERT_EQ(gpdf_doc_delete(l.doc, {5, 0}), GPDF_OK);
  ASSERT_EQ(gpdf_doc_add(l.doc, make("(gone again)"), &added), GPDF_OK);
  ASSERT_EQ(gpdf_doc_delete(l.doc, added), GPDF_OK);
  const string out = appended(l);
  const string tail = out.substr(l.bytes.size());
  /* A list from object 0; a number the file never had was never used. */
  EXPECT_NE(tail.find("xref\n0 1\n0000000003 65535 f \n"
                      "3 1\n0000000005 00001 f \n"
                      "5 2\n0000000006 00001 f \n0000000000 00000 f \n"),
      string::npos)
      << tail;
  EXPECT_EQ(tail.find("(gone again)"), string::npos) << tail;
  Loaded back(out, true);
  EXPECT_EQ(resolved(back, 3), "null");
  EXPECT_EQ(resolved(back, 3, 1), "null");
  EXPECT_EQ(resolved(back, 4), "(four)");
}

TEST(Append, AStreamIsStoredAsGivenOrCompressed) {
  Loaded l(three());
  const string data(400, 'z');
  Make make;
  const GPDF_Object * stream = nullptr;
  ASSERT_EQ(gpdf_object_new_stream(make.arena, make("<</Length 7>>"),
                data.data(), data.size(), &stream),
      GPDF_OK);
  ASSERT_EQ(gpdf_doc_set(l.doc, {3, 0}, stream), GPDF_OK);
  GPDF_SaveOptions options = appending();
  const string plain = saved(l, &options);
  EXPECT_NE(plain.find("<</Length 400>>\nstream\n" + data), string::npos);
  options.compress_streams = true;
  const string small = saved(l, &options);
  EXPECT_LT(small.size(), plain.size() - 300);
  Loaded back(small, true);
  uint32_t at = 0;
  EXPECT_EQ(gpdf_same_graph(l.doc, back.doc, &at), nullptr);
}

TEST(Append, OffsetsAreCountedFromTheHeader) {
  const string junk = "junk before the header\n";
  for (const string & source :
      {junk + three(), junk + streamed({CATALOG, PAGES})}) {
    Loaded l(source);
    ASSERT_EQ(l.result, GPDF_OK);
    ASSERT_FALSE(gpdf_doc_is_repaired(l.doc));
    Make make;
    GPDF_Ref added = {};
    ASSERT_EQ(gpdf_doc_add(l.doc, make("(new)"), &added), GPDF_OK);
    const GPDF_SaveOptions options = appending();
    const string out = saved(l, &options);
    Loaded back(out);
    ASSERT_EQ(back.result, GPDF_OK);
    EXPECT_EQ(resolved(back, added.number), "(new)");
    EXPECT_FALSE(gpdf_doc_is_repaired(back.doc));
  }
}

TEST(Append, AFileWithoutAnEndOfLineGetsOne) {
  string source = three();
  source.pop_back();
  Loaded l(source);
  ASSERT_EQ(l.result, GPDF_OK);
  Make make;
  ASSERT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("(c)")), GPDF_OK);
  const string out = appended(l);
  EXPECT_EQ(out.substr(source.size(), 9), "\n3 0 obj\n");
}

TEST(Append, TheIdentifierIsGivenOrMadeFromTheContent) {
  Loaded l(three());
  Make make;
  ASSERT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("(c)")), GPDF_OK);
  GPDF_SaveOptions options = appending();
  const string made = saved(l, &options);
  ASSERT_EQ(gpdf_doc_set(l.doc, {3, 0}, make("(d)")), GPDF_OK);
  const string other = saved(l, &options);
  const size_t at = made.find("/ID [", l.bytes.size());
  ASSERT_NE(at, string::npos);
  EXPECT_NE(made.substr(at), other.substr(other.find("/ID [", l.bytes.size())));
  options.id = reinterpret_cast<const uint8_t *>("mine");
  options.id_length = 4;
  EXPECT_NE(saved(l, &options).find("/ID [(first)(mine)]"), string::npos);
}

TEST(Append, ASignedDocumentIsAppendedToUnasked) {
  const string signature =
      "<</Type /Sig /ByteRange [0 1 2 3] /Contents <00>>>";
  const string source = file(
      {"<</Type /Catalog /Pages 2 0 R /F 3 0 R>>", PAGES, signature, "(x)"});
  Loaded l(source);
  Make make;
  ASSERT_EQ(gpdf_doc_set(l.doc, {2, 0},
                make("<</Type /Pages /Kids [] /Count 0 /New true>>")),
      GPDF_OK);
  const string out = saved(l);
  EXPECT_EQ(out.substr(0, source.size()), source);
  EXPECT_GT(out.size(), source.size());
  GPDF_SaveOptions options = {};
  options.break_signatures = true;
  EXPECT_EQ(saved(l, &options).find("(x)"), string::npos) << "rewritten";

  /* A change that takes the signature away leaves nothing to keep. */
  ASSERT_EQ(gpdf_doc_set(l.doc, {1, 0}, make(CATALOG)), GPDF_OK);
  EXPECT_NE(saved(l).substr(0, source.size()), source);
}

TEST(Append, ARepairedDocumentIsNot) {
  /* Found on loading. */
  const string whole = three();
  Loaded l(whole.substr(0, whole.find("xref\n")));
  ASSERT_EQ(l.result, GPDF_OK);
  ASSERT_TRUE(gpdf_doc_is_repaired(l.doc));
  GPDF_SaveOptions options = appending();
  EXPECT_EQ(saved(l, &options), refused(GPDF_ERR_UNSUPPORTED));
  EXPECT_TRUE(l.reported(GPDF_DIAG_SAVE_REPAIRED));

  /* Found only by reading an object nothing has asked for yet. */
  string shifted = three();
  const auto entry = [&](const char * object) {
    char line[16];
    snprintf(line, sizeof line, "%010zu", shifted.find(object));
    return string(line);
  };
  shifted.replace(shifted.find(entry("3 0 obj")), 10, entry("2 0 obj"));
  Loaded later(shifted);
  ASSERT_EQ(later.result, GPDF_OK);
  EXPECT_EQ(saved(later, &options), refused(GPDF_ERR_UNSUPPORTED));
  EXPECT_TRUE(later.reported(GPDF_DIAG_SAVE_REPAIRED));
  /* Unasked, it is written anew. */
  EXPECT_EQ(saved(later).substr(0, 8), "%PDF-1.7");
}

TEST(Append, ReadingEverythingKeepsToTheCache) {
  std::vector<string> objects = {CATALOG, PAGES};
  for (int i = 0; i < 40; i++) {
    objects.push_back("(" + string(1000, 'a') + ")");
  }
  GPDF_Limits limits;
  gpdf_limits_default(&limits);
  limits.max_cache_bytes = 24000;
  Loaded l(file(objects), false, &limits);
  ASSERT_EQ(l.result, GPDF_OK);
  const GPDF_SaveOptions options = appending();
  EXPECT_EQ(saved(l, &options), l.bytes);
  EXPECT_FALSE(l.reported(GPDF_DIAG_LIMIT_CACHE));
}

TEST(Append, TheModeMustBeOne) {
  Loaded l(three());
  GPDF_SaveOptions options = {};
  options.mode = GPDF_SAVE_MODE_COUNT;
  EXPECT_EQ(saved(l, &options), refused(GPDF_ERR_INVALID));
}

/* ---- Allocation failure ------------------------------------------------- */

/* Each change, and the append after them, with each allocation failing. */
TEST(AllocationFailure, ChangingAndAppending) {
  for (const string & source :
      {three(), streamed({CATALOG, PAGES, "(three)"})}) {
    string expected;
    for (size_t at = 0;; at++) {
      Failing failing;
      GPDF_Source * from = nullptr;
      GPDF_Doc * doc = nullptr;
      Make make;
      ASSERT_EQ(gpdf_source_create_memory(
                    nullptr, source.data(), source.size(), &from),
          GPDF_OK);
      ASSERT_EQ(gpdf_doc_load(&failing.allocator, from, nullptr, &doc), GPDF_OK);
      const GPDF_Object * value = make("<</A [(a) << /B 1 >>] /C (d)>>");
      const GPDF_Object * stream = nullptr;
      ASSERT_EQ(gpdf_object_new_stream(
                    make.arena, make("<<>>"), "data", 4, &stream),
          GPDF_OK);
      failing.left = at;
      GPDF_Ref added = {};
      uint8_t * data = nullptr;
      size_t length = 0;
      const GPDF_SaveOptions options = appending();
      GPDF_Result r = gpdf_doc_add(doc, value, &added);
      if (r == GPDF_OK) {
        r = gpdf_doc_set(doc, {2, 0}, stream);
      }
      if (r == GPDF_OK) {
        r = gpdf_doc_set_info(doc, &added);
      }
      if (r == GPDF_OK) {
        r = gpdf_doc_delete(doc, added);
      }
      if (r == GPDF_OK) {
        r = gpdf_doc_save_to_memory(doc, &options, &data, &length);
      }
      if (failing.failed) {
        EXPECT_EQ(r, GPDF_ERR_OOM) << at;
      } else {
        EXPECT_EQ(r, GPDF_OK);
        expected.assign(reinterpret_cast<char *>(data), length);
      }
      failing.allocator.free_fn(&failing, data);
      failing.left = SIZE_MAX;
      gpdf_doc_free(doc);
      gpdf_source_destroy(from);
      EXPECT_EQ(failing.live, 0u) << at;
      if (!failing.failed) {
        break;
      }
    }
    Loaded back(expected, true);
    EXPECT_EQ(back.result, GPDF_OK);
  }
}

} // namespace

int main(int argc, char * argv[]) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
