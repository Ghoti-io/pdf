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
 * The object model, the canonical form and digest, diagnostics, every limit at
 * its bound, and every allocation failing in turn.
 */

#include <ghoti.io/pdf/pdf.h>
#include <ghoti.io/security/sha256.h>

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using std::string;
using namespace std::string_literals;

namespace {

struct Arena {
  GPDF_Arena * arena = nullptr;
  Arena() { EXPECT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK); }
  ~Arena() { gpdf_arena_destroy(arena); }
  operator GPDF_Arena *() const { return arena; }
};

string dump(const GPDF_Object * object) {
  char * text = nullptr;
  size_t length = 0;
  EXPECT_EQ(gpdf_object_dump(nullptr, object, &text, &length), GPDF_OK);
  if (!text) {
    return "";
  }
  EXPECT_EQ(text[length], '\0');
  string out(text, length);
  gpdf_allocator_default()->free_fn(gpdf_allocator_default()->ctx, text);
  return out;
}

const GPDF_Object * parse(GPDF_Arena * arena, const string & text) {
  GPDF_Parsed out;
  EXPECT_EQ(gpdf_object_parse(arena, text.data(), text.size(), nullptr, &out),
      GPDF_OK)
      << text;
  return out.object;
}

} // namespace

TEST(Model, ValuesComeBackAsGiven) {
  Arena a;
  const GPDF_Object * o = nullptr;
  bool b = false;
  int64_t i = 0;
  double d = 0;
  const uint8_t * bytes = nullptr;
  size_t length = 0;
  GPDF_Ref ref = {};

  ASSERT_EQ(gpdf_object_new_null(a, &o), GPDF_OK);
  EXPECT_EQ(gpdf_object_type(o), GPDF_OBJECT_NULL);
  ASSERT_EQ(gpdf_object_new_boolean(a, true, &o), GPDF_OK);
  ASSERT_EQ(gpdf_object_boolean(o, &b), GPDF_OK);
  EXPECT_TRUE(b);
  ASSERT_EQ(gpdf_object_new_integer(a, -5, &o), GPDF_OK);
  ASSERT_EQ(gpdf_object_integer(o, &i), GPDF_OK);
  EXPECT_EQ(i, -5);
  ASSERT_EQ(gpdf_object_number(o, &d), GPDF_OK);
  EXPECT_EQ(d, -5.0);
  ASSERT_EQ(gpdf_object_new_real(a, 2.5, &o), GPDF_OK);
  ASSERT_EQ(gpdf_object_number(o, &d), GPDF_OK);
  EXPECT_EQ(d, 2.5);
  EXPECT_EQ(gpdf_object_integer(o, &i), GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_object_new_string(a, "a\0b", 3, &o), GPDF_OK);
  ASSERT_EQ(gpdf_object_string(o, &bytes, &length), GPDF_OK);
  EXPECT_EQ(string(reinterpret_cast<const char *>(bytes), length), "a\0b"s);
  EXPECT_EQ(bytes[length], 0);
  EXPECT_EQ(gpdf_object_name(o, &bytes, &length), GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_object_new_name(a, nullptr, 0, &o), GPDF_OK);
  ASSERT_EQ(gpdf_object_name(o, &bytes, &length), GPDF_OK);
  EXPECT_EQ(length, 0u);
  ASSERT_EQ(gpdf_object_new_reference(a, {9, 2}, &o), GPDF_OK);
  ASSERT_EQ(gpdf_object_reference(o, &ref), GPDF_OK);
  EXPECT_EQ(ref.number, 9u);
  EXPECT_EQ(ref.generation, 2u);
}

TEST(Model, ContainersPointAtTheirParts) {
  Arena a;
  const GPDF_Object * key = nullptr;
  const GPDF_Object * value = nullptr;
  const GPDF_Object * o = nullptr;
  const GPDF_Object * s = nullptr;
  ASSERT_EQ(gpdf_object_new_name(a, "K", 1, &key), GPDF_OK);
  ASSERT_EQ(gpdf_object_new_integer(a, 1, &value), GPDF_OK);
  const GPDF_Object * items[] = {key, value};

  ASSERT_EQ(gpdf_object_new_array(a, items, 2, &o), GPDF_OK);
  EXPECT_EQ(gpdf_array_count(o), 2u);
  EXPECT_EQ(gpdf_array_get(o, 1), value);
  EXPECT_EQ(gpdf_array_get(o, 2), nullptr);
  ASSERT_EQ(gpdf_object_new_array(a, nullptr, 0, &o), GPDF_OK);
  EXPECT_EQ(dump(o), "[]");

  ASSERT_EQ(gpdf_object_new_dictionary(a, &key, &value, 1, &o), GPDF_OK);
  EXPECT_EQ(gpdf_dictionary_count(o), 1u);
  EXPECT_EQ(gpdf_dictionary_key(o, 0), key);
  EXPECT_EQ(gpdf_dictionary_value(o, 0), value);
  EXPECT_EQ(gpdf_dictionary_key(o, 1), nullptr);
  EXPECT_EQ(gpdf_dictionary_value(o, 1), nullptr);
  EXPECT_EQ(gpdf_dictionary_find(o, "K"), value);
  EXPECT_EQ(gpdf_dictionary_find(o, "J"), nullptr);
  EXPECT_EQ(gpdf_dictionary_find(o, "KK"), nullptr);
  EXPECT_EQ(gpdf_dictionary_find(o, ""), nullptr);
  EXPECT_EQ(gpdf_dictionary_find_bytes(o, "Kx", 1), value);

  ASSERT_EQ(gpdf_object_new_stream(a, o, "data", 4, &s), GPDF_OK);
  EXPECT_EQ(gpdf_stream_dictionary(s), o);
  EXPECT_EQ(gpdf_dictionary_find(s, "K"), value);
  EXPECT_EQ(dump(s), "<</K 1>>\nstream\ndata\nendstream");
}

TEST(Model, FindAmongManyKeys) {
  Arena a;
  string text = "<<";
  for (int i = 0; i < 300; i++) {
    text += "/k" + std::to_string(i) + " " + std::to_string(i);
  }
  const GPDF_Object * d = parse(a, text + ">>");
  for (int i = 0; i < 300; i++) {
    int64_t v = -1;
    string key = "k" + std::to_string(i);
    ASSERT_EQ(gpdf_object_integer(gpdf_dictionary_find(d, key.c_str()), &v),
        GPDF_OK)
        << key;
    EXPECT_EQ(v, i);
  }
}

TEST(Model, BadArgumentsAreRefused) {
  Arena a;
  const GPDF_Object * o = nullptr;
  const GPDF_Object * n = nullptr;
  bool b = false;
  ASSERT_EQ(gpdf_object_new_integer(a, 1, &n), GPDF_OK);
  const GPDF_Object * holes[] = {n, nullptr};
  const GPDF_Object * d = parse(a, "<<>>");

  EXPECT_EQ(gpdf_arena_create(nullptr, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_null(nullptr, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_null(a, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_real(a, INFINITY, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_real(a, -INFINITY, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_real(a, NAN, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_string(a, nullptr, 1, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_array(a, nullptr, 1, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_array(a, holes, 2, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_dictionary(a, &n, &n, 1, &o), GPDF_ERR_INVALID)
      << "a key must be a name";
  EXPECT_EQ(gpdf_object_new_stream(a, n, nullptr, 0, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_new_stream(a, d, nullptr, 1, &o), GPDF_ERR_INVALID);
  EXPECT_EQ(o, nullptr) << "nothing is written on failure";

  EXPECT_EQ(gpdf_object_type(nullptr), GPDF_OBJECT_NULL);
  EXPECT_EQ(gpdf_object_boolean(n, &b), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_boolean(nullptr, &b), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_number(d, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_reference(n, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_array_count(d), 0u);
  EXPECT_EQ(gpdf_array_get(n, 0), nullptr);
  EXPECT_EQ(gpdf_dictionary_count(n), 0u);
  EXPECT_EQ(gpdf_dictionary_find(n, "K"), nullptr);
  EXPECT_EQ(gpdf_dictionary_find(d, nullptr), nullptr);
  EXPECT_EQ(gpdf_stream_dictionary(d), nullptr);
  gpdf_arena_destroy(nullptr);
  EXPECT_EQ(gpdf_arena_bytes(nullptr), 0u);
}

TEST(Model, TheArenaCountsWhatItTakes) {
  Arena a;
  const GPDF_Object * big = nullptr;
  const GPDF_Object * small = nullptr;
  size_t before = gpdf_arena_bytes(a);
  string text(100000, 'x');
  ASSERT_EQ(gpdf_object_new_string(a, text.data(), text.size(), &big), GPDF_OK);
  EXPECT_GE(gpdf_arena_bytes(a) - before, text.size());
  ASSERT_EQ(gpdf_object_new_integer(a, 1, &small), GPDF_OK);
  EXPECT_EQ(dump(big), "(" + text + ")");
}

TEST(Dump, RealsAreShortestAndHaveNoExponent) {
  Arena a;
  const struct {
    double value;
    const char * text;
  } cases[] = {{0.1, "0.1"}, {100.0, "100.0"}, {0.001, "0.001"},
      {-12.5, "-12.5"}, {1e21, "1000000000000000000000.0"},
      {1.5e-7, "0.00000015"}};
  for (const auto & c : cases) {
    const GPDF_Object * o = nullptr;
    ASSERT_EQ(gpdf_object_new_real(a, c.value, &o), GPDF_OK);
    EXPECT_EQ(dump(o), c.text);
  }
  for (double v : {1.7976931348623157e308, 4.9406564584124654e-324, 1.0 / 3}) {
    const GPDF_Object * o = nullptr;
    double back = 0;
    ASSERT_EQ(gpdf_object_new_real(a, v, &o), GPDF_OK);
    ASSERT_EQ(gpdf_object_number(parse(a, dump(o)), &back), GPDF_OK);
    EXPECT_EQ(back, v);
  }
}

TEST(Dump, EveryByteOfAStringAndANameReadsBack) {
  Arena a;
  string every;
  for (int i = 0; i < 256; i++) {
    every += static_cast<char>(i);
  }
  for (bool name : {false, true}) {
    const GPDF_Object * o = nullptr;
    const uint8_t * bytes = nullptr;
    size_t length = 0;
    ASSERT_EQ((name ? gpdf_object_new_name : gpdf_object_new_string)(
                  a, every.data(), every.size(), &o),
        GPDF_OK);
    string text = dump(o);
    for (char c : text) {
      ASSERT_TRUE(c >= 0x20 && c <= 0x7E) << int(c);
    }
    const GPDF_Object * back = parse(a, text);
    ASSERT_EQ((name ? gpdf_object_name : gpdf_object_string)(
                  back, &bytes, &length),
        GPDF_OK);
    EXPECT_EQ(string(reinterpret_cast<const char *>(bytes), length), every);
  }
}

TEST(Dump, ANumberSignInANameIsEscaped) {
  Arena a;
  const GPDF_Object * o = nullptr;
  ASSERT_EQ(gpdf_object_new_name(a, "a#41", 4, &o), GPDF_OK);
  EXPECT_EQ(dump(o), "/a#2341");
}

TEST(Dump, ArgumentsAreChecked) {
  Arena a;
  const GPDF_Object * o = parse(a, "1");
  char * text = nullptr;
  size_t length = 0;
  uint8_t digest[GPDF_OBJECT_DIGEST_BYTES];
  EXPECT_EQ(gpdf_object_dump(nullptr, nullptr, &text, &length),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_dump(nullptr, o, nullptr, &length), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_dump(nullptr, o, &text, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_digest(nullptr, nullptr, digest), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_digest(nullptr, o, nullptr), GPDF_ERR_INVALID);
}

TEST(Digest, IsTheSha256OfTheCanonicalForm) {
  Arena a;
  const GPDF_Object * o =
      parse(a, "<</A [1 2.5 (x) /y true null 3 0 R <<>>]>>");
  uint8_t digest[GPDF_OBJECT_DIGEST_BYTES];
  uint8_t expected[GPDF_OBJECT_DIGEST_BYTES];
  string text = dump(o);
  ASSERT_EQ(gpdf_object_digest(nullptr, o, digest), GPDF_OK);
  ASSERT_EQ(gsec_sha256(text.data(), text.size(), expected), GSEC_OK);
  EXPECT_EQ(memcmp(digest, expected, sizeof digest), 0);
  ASSERT_EQ(
      gpdf_object_digest(nullptr, parse(a, "<</B 1 /A 2>>"), digest), GPDF_OK);
  ASSERT_EQ(gpdf_object_digest(nullptr, parse(a, "<</A 2 /B 1>>"), expected),
      GPDF_OK);
  EXPECT_NE(memcmp(digest, expected, sizeof digest), 0)
      << "the order of entries counts";
}

TEST(Diagnostics, KeepTheFirstAndCountTheRest) {
  Arena a;
  GPDF_Diagnostics * d = nullptr;
  ASSERT_EQ(gpdf_diagnostics_create(nullptr, 2, &d), GPDF_OK);
  GPDF_ParseOptions options = {};
  options.diagnostics = d;
  GPDF_Parsed out;
  const string text = "[/a# /b# /c# /d#]";
  ASSERT_EQ(gpdf_object_parse(a, text.data(), text.size(), &options, &out),
      GPDF_OK);
  EXPECT_EQ(gpdf_diagnostics_count(d), 2u);
  EXPECT_EQ(gpdf_diagnostics_dropped(d), 2u);
  ASSERT_NE(gpdf_diagnostics_get(d, 1), nullptr);
  EXPECT_EQ(gpdf_diagnostics_get(d, 1)->offset, 5u);
  EXPECT_EQ(gpdf_diagnostics_get(d, 2), nullptr);

  /* A full collector does not lose why a parse failed. */
  ASSERT_EQ(gpdf_object_parse(a, "(", 1, &options, &out), GPDF_ERR_CORRUPT);
  EXPECT_EQ(out.failure.code, GPDF_DIAG_UNEXPECTED_END);
  gpdf_diagnostics_destroy(d);
}

TEST(Diagnostics, EveryCodeHasItsOwnDescription) {
  std::set<string> seen;
  for (int i = 0; i < GPDF_DIAG_CODE_COUNT; i++) {
    const char * text =
        gpdf_diagnostic_string(static_cast<GPDF_DiagnosticCode>(i));
    ASSERT_NE(text, nullptr);
    EXPECT_STRNE(text, "Unknown diagnostic") << i;
    EXPECT_TRUE(seen.insert(text).second) << i << " " << text;
  }
  EXPECT_STREQ(
      gpdf_diagnostic_string(GPDF_DIAG_CODE_COUNT), "Unknown diagnostic");
}

TEST(Diagnostics, ArgumentsAreChecked) {
  EXPECT_EQ(
      gpdf_diagnostics_create(nullptr, 1, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_diagnostics_count(nullptr), 0u);
  EXPECT_EQ(gpdf_diagnostics_dropped(nullptr), 0u);
  EXPECT_EQ(gpdf_diagnostics_get(nullptr, 0), nullptr);
  gpdf_diagnostics_destroy(nullptr);
}

namespace {

/** `within` parses under the limits and `beyond` is refused for this code. */
void bound(const GPDF_Limits & limits, const string & within,
    const string & beyond, GPDF_DiagnosticCode code, bool indirect = false) {
  Arena a;
  GPDF_ParseOptions options = {};
  options.limits = &limits;
  GPDF_Parsed out;
  auto run = indirect ? gpdf_indirect_object_parse : gpdf_object_parse;
  EXPECT_EQ(run(a, within.data(), within.size(), &options, &out), GPDF_OK)
      << within;
  EXPECT_EQ(run(a, beyond.data(), beyond.size(), &options, &out),
      GPDF_ERR_LIMIT)
      << beyond;
  EXPECT_EQ(out.object, nullptr) << beyond;
  EXPECT_EQ(out.failure.code, code) << beyond;
}

GPDF_Limits defaults() {
  GPDF_Limits l;
  gpdf_limits_default(&l);
  return l;
}

} // namespace

TEST(Bounds, Nesting) {
  GPDF_Limits l = defaults();
  l.max_nesting = 2;
  bound(l, "[<<>>]", "[<</a []>>]", GPDF_DIAG_LIMIT_NESTING);
  l.max_nesting = 0;
  bound(l, "1", "[]", GPDF_DIAG_LIMIT_NESTING);
}

TEST(Bounds, TheDefaultNestingIs256) {
  bound(defaults(), string(256, '[') + string(256, ']'),
      string(257, '[') + string(257, ']'), GPDF_DIAG_LIMIT_NESTING);
}

TEST(Bounds, DepthIsNotTheCStack) {
  GPDF_Limits l = defaults();
  l.max_nesting = 300000;
  Arena a;
  GPDF_ParseOptions options = {};
  options.limits = &l;
  GPDF_Parsed out;
  string text = string(300000, '[') + string(300000, ']');
  ASSERT_EQ(gpdf_object_parse(a, text.data(), text.size(), &options, &out),
      GPDF_OK);
  EXPECT_EQ(dump(out.object), text);
}

TEST(Bounds, StringAndName) {
  GPDF_Limits l = defaults();
  l.max_string_bytes = 3;
  bound(l, "(abc)", "(abcd)", GPDF_DIAG_LIMIT_STRING);
  bound(l, "(\\101\\\nbc)", "<41424344>", GPDF_DIAG_LIMIT_STRING);
  bound(l, "<41424>", "<4142434>", GPDF_DIAG_LIMIT_STRING);
  l.max_name_bytes = 3;
  bound(l, "/a#62c", "/abcd", GPDF_DIAG_LIMIT_NAME);
}

TEST(Bounds, ArrayAndDictionary) {
  GPDF_Limits l = defaults();
  l.max_array_items = 2;
  bound(l, "[1 [2 3]]", "[1 2 3]", GPDF_DIAG_LIMIT_ARRAY);
  bound(l, "[1 0 R 2]", "[1 2 []]", GPDF_DIAG_LIMIT_ARRAY);
  l.max_dict_entries = 1;
  bound(l, "<</A <</B 1>>>>", "<</A 1 /B 2>>", GPDF_DIAG_LIMIT_DICT);
}

TEST(Bounds, StreamObjectNumberAndInput) {
  GPDF_Limits l = defaults();
  l.max_stream_bytes = 3;
  bound(l, "1 0 obj <</Length 3>> stream\nabc\nendstream endobj",
      "1 0 obj <</Length 4>> stream\nabcd\nendstream endobj",
      GPDF_DIAG_LIMIT_STREAM, true);
  l.max_objects = 7;
  bound(l, "7 0 obj 1 endobj", "8 0 obj 1 endobj",
      GPDF_DIAG_LIMIT_OBJECT_NUMBER, true);
  l.max_file_bytes = 4;
  bound(l, "1234", "12345", GPDF_DIAG_LIMIT_INPUT);
}

namespace {

/** Fails the allocation numbered `fail_at`, and counts what is not freed. */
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
    return malloc(n);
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
    return realloc(old, n);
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

/** Parse, dump and digest one object that needs every kind of growth. */
GPDF_Result everything(Failing & f, const string & text, string * out_dump) {
  GPDF_Arena * arena = nullptr;
  GPDF_Diagnostics * diagnostics = nullptr;
  char * dumped = nullptr;
  size_t length = 0;
  uint8_t digest[GPDF_OBJECT_DIGEST_BYTES];
  GPDF_ParseOptions options = {};
  GPDF_Parsed parsed = {};

  GPDF_Result result = gpdf_diagnostics_create(&f.allocator, 100, &diagnostics);
  if (result == GPDF_OK) {
    result = gpdf_arena_create(&f.allocator, &arena);
  }
  if (result == GPDF_OK) {
    options.diagnostics = diagnostics;
    result = gpdf_indirect_object_parse(
        arena, text.data(), text.size(), &options, &parsed);
    if (result != GPDF_OK) {
      EXPECT_EQ(parsed.object, nullptr);
    }
  }
  if (result == GPDF_OK) {
    result = gpdf_object_dump(&f.allocator, parsed.object, &dumped, &length);
  }
  if (result == GPDF_OK) {
    *out_dump = string(dumped, length);
    result = gpdf_object_digest(&f.allocator, parsed.object, digest);
  }
  f.allocator.free_fn(f.allocator.ctx, dumped);
  gpdf_arena_destroy(arena);
  gpdf_diagnostics_destroy(diagnostics);
  return result;
}

} // namespace

TEST(AllocationFailure, EveryOneIsReportedAndNothingLeaks) {
  string body = "<</Deep " + string(40, '[') + string(40, ']') + " /Many [";
  for (int i = 0; i < 40; i++) {
    body += "(s" + std::to_string(i) + ") /n#";
  }
  body += "] /Long (" + string(5000, 'x') + ") /Hex <" + string(400, 'a') +
      "> /Ref 1 0 R /Ref 2.5 /Length 5000>>";
  const string text =
      "3 0 obj " + body + " stream\n" + string(5000, 'y') + "\nendstream endobj";

  Failing clean;
  string expected;
  ASSERT_EQ(everything(clean, text, &expected), GPDF_OK);
  EXPECT_EQ(clean.live, 0);
  ASSERT_GT(clean.calls, 15);

  long reported = 0;
  for (long i = 0; i < clean.calls; i++) {
    Failing f;
    f.fail_at = i;
    string got;
    GPDF_Result result = everything(f, text, &got);
    EXPECT_EQ(f.live, 0) << "allocation " << i;
    if (result == GPDF_OK) {
      /* Only a diagnostic may be lost without a failure. */
      EXPECT_EQ(got, expected) << "allocation " << i;
    } else {
      EXPECT_EQ(result, GPDF_ERR_OOM) << "allocation " << i;
      reported++;
    }
  }
  EXPECT_GE(reported, clean.calls - 6);
}

TEST(AllocationFailure, TheConstructorsReportIt) {
  Failing f;
  GPDF_Arena * arena = nullptr;
  ASSERT_EQ(gpdf_arena_create(&f.allocator, &arena), GPDF_OK);
  const GPDF_Object * name = nullptr;
  const GPDF_Object * dictionary = nullptr;
  ASSERT_EQ(gpdf_object_new_name(arena, "K", 1, &name), GPDF_OK);
  ASSERT_EQ(gpdf_object_new_dictionary(arena, &name, &name, 1, &dictionary),
      GPDF_OK);
  const string big(100000, 'x');
  const GPDF_Object * o = nullptr;
  /* Each request is larger than a chunk, so each must allocate. */
  std::vector<const GPDF_Object *> many(10000, name);
  f.fail_at = f.calls;
  EXPECT_EQ(gpdf_object_new_string(arena, big.data(), big.size(), &o),
      GPDF_ERR_OOM);
  f.fail_at = f.calls;
  EXPECT_EQ(gpdf_object_new_name(arena, big.data(), big.size(), &o),
      GPDF_ERR_OOM);
  f.fail_at = f.calls;
  EXPECT_EQ(gpdf_object_new_array(arena, many.data(), many.size(), &o),
      GPDF_ERR_OOM);
  f.fail_at = f.calls;
  EXPECT_EQ(gpdf_object_new_dictionary(
                arena, many.data(), many.data(), many.size(), &o),
      GPDF_ERR_OOM);
  f.fail_at = f.calls;
  EXPECT_EQ(gpdf_object_new_stream(
                arena, dictionary, big.data(), big.size(), &o),
      GPDF_ERR_OOM);
  EXPECT_EQ(o, nullptr);
  gpdf_arena_destroy(arena);
  EXPECT_EQ(f.live, 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
