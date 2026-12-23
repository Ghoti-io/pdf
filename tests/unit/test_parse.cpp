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
 * Every token rule of ISO 32000-1 7.2 and the written forms of 7.3, and what
 * each refusal says.
 */

#include <ghoti.io/pdf/pdf.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

using std::string;
using namespace std::string_literals;

namespace {

struct Parse {
  GPDF_Arena * arena = nullptr;
  GPDF_Diagnostics * diagnostics = nullptr;
  GPDF_ParseOptions options = {};
  GPDF_Parsed parsed = {};
  GPDF_Result result = GPDF_ERR_INTERNAL;

  Parse() {
    EXPECT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK);
    EXPECT_EQ(gpdf_diagnostics_create(nullptr, 100, &diagnostics), GPDF_OK);
    options.diagnostics = diagnostics;
  }
  explicit Parse(const string & text) : Parse() { direct(text); }
  ~Parse() {
    gpdf_arena_destroy(arena);
    gpdf_diagnostics_destroy(diagnostics);
  }
  Parse(const Parse &) = delete;

  Parse & direct(const string & text) {
    result = gpdf_object_parse(
        arena, text.data(), text.size(), &options, &parsed);
    return *this;
  }
  Parse & indirect(const string & text) {
    result = gpdf_indirect_object_parse(
        arena, text.data(), text.size(), &options, &parsed);
    return *this;
  }
  const GPDF_Object * object() const { return parsed.object; }
  GPDF_DiagnosticCode failure() const { return parsed.failure.code; }
  std::vector<GPDF_DiagnosticCode> codes() const {
    std::vector<GPDF_DiagnosticCode> out;
    for (size_t i = 0; i < gpdf_diagnostics_count(diagnostics); i++) {
      out.push_back(gpdf_diagnostics_get(diagnostics, i)->code);
    }
    return out;
  }
  string dump() const {
    char * text = nullptr;
    size_t length = 0;
    if (gpdf_object_dump(nullptr, parsed.object, &text, &length) != GPDF_OK) {
      return "(no object)";
    }
    string out(text, length);
    gpdf_allocator_default()->free_fn(gpdf_allocator_default()->ctx, text);
    return out;
  }
};

using Codes = std::vector<GPDF_DiagnosticCode>;

/** The canonical form of what `text` parses to, with no diagnostic. */
string clean(const string & text) {
  Parse p(text);
  EXPECT_EQ(p.result, GPDF_OK) << text;
  EXPECT_EQ(p.codes(), Codes{}) << text;
  return p.dump();
}

string string_of(const string & text) {
  Parse p(text);
  const uint8_t * bytes = nullptr;
  size_t length = 0;
  EXPECT_EQ(p.result, GPDF_OK) << text;
  if (gpdf_object_string(p.object(), &bytes, &length) != GPDF_OK) {
    ADD_FAILURE() << "not a string: " << text;
    return "";
  }
  return string(reinterpret_cast<const char *>(bytes), length);
}

string name_of(const string & text) {
  Parse p(text);
  const uint8_t * bytes = nullptr;
  size_t length = 0;
  EXPECT_EQ(p.result, GPDF_OK) << text;
  if (gpdf_object_name(p.object(), &bytes, &length) != GPDF_OK) {
    ADD_FAILURE() << "not a name: " << text;
    return "";
  }
  return string(reinterpret_cast<const char *>(bytes), length);
}

void refused(const string & text, GPDF_DiagnosticCode code, size_t offset) {
  Parse p(text);
  EXPECT_EQ(p.result, GPDF_ERR_CORRUPT) << text;
  EXPECT_EQ(p.object(), nullptr) << text;
  EXPECT_EQ(p.failure(), code) << text;
  EXPECT_EQ(p.parsed.failure.offset, offset) << text;
  EXPECT_EQ(p.codes(), Codes{code}) << text;
}

} // namespace

TEST(WhiteSpace, EachOfTheSixSeparates) {
  for (char c : "\0\t\n\f\r "s) {
    EXPECT_EQ(clean("[1"s + c + "2]"), "[1 2]") << int(c);
  }
}

TEST(WhiteSpace, OtherControlCharactersAreRegular) {
  refused("true\v", GPDF_DIAG_UNKNOWN_KEYWORD, 0);
  EXPECT_EQ(name_of("/a\vb"), "a\vb");
}

TEST(Comments, CountAsWhiteSpaceToTheEndOfTheLine) {
  EXPECT_EQ(clean("[1%] >> (\n2]"), "[1 2]");
  EXPECT_EQ(clean("%x\r7"), "7");
  EXPECT_EQ(clean("[/a%b\n]"), "[/a]");
  EXPECT_EQ(string_of("(%not one)"), "%not one");
  refused("[%]", GPDF_DIAG_UNEXPECTED_END, 3);
}

TEST(Delimiters, EndATokenWithoutSpace) {
  EXPECT_EQ(clean("[/a/b(c)<64>[1]<<>>true/d]"),
      "[/a /b (c) (d) [1] <<>> true /d]");
}

TEST(Booleans, AndNullAreCaseSensitive) {
  EXPECT_EQ(clean("true"), "true");
  EXPECT_EQ(clean("false"), "false");
  EXPECT_EQ(clean("null"), "null");
  refused("True", GPDF_DIAG_UNKNOWN_KEYWORD, 0);
  refused("nul", GPDF_DIAG_UNKNOWN_KEYWORD, 0);
}

TEST(Numbers, Integers) {
  EXPECT_EQ(clean("123"), "123");
  EXPECT_EQ(clean("43445"), "43445");
  EXPECT_EQ(clean("+17"), "17");
  EXPECT_EQ(clean("-98"), "-98");
  EXPECT_EQ(clean("0"), "0");
  EXPECT_EQ(clean("-0"), "0");
  EXPECT_EQ(clean("007"), "7");
  EXPECT_EQ(clean("9223372036854775807"), "9223372036854775807");
  EXPECT_EQ(clean("-9223372036854775808"), "-9223372036854775808");
  EXPECT_EQ(gpdf_object_type(Parse("5").object()), GPDF_OBJECT_INTEGER);
}

TEST(Numbers, AnIntegerTooLargeIsAReal) {
  for (const char * text : {"9223372036854775808", "-9223372036854775809",
           "18446744073709551616"}) {
    Parse p(text);
    ASSERT_EQ(p.result, GPDF_OK) << text;
    EXPECT_EQ(gpdf_object_type(p.object()), GPDF_OBJECT_REAL) << text;
    EXPECT_EQ(p.codes(), Codes{GPDF_DIAG_INTEGER_AS_REAL}) << text;
  }
}

TEST(Numbers, Reals) {
  EXPECT_EQ(clean("34.5"), "34.5");
  EXPECT_EQ(clean("-3.62"), "-3.62");
  EXPECT_EQ(clean("+123.6"), "123.6");
  EXPECT_EQ(clean("4."), "4.0");
  EXPECT_EQ(clean("-.002"), "-0.002");
  EXPECT_EQ(clean("0.0"), "0.0");
  EXPECT_EQ(clean("-0."), "-0.0");
  EXPECT_EQ(gpdf_object_type(Parse("4.").object()), GPDF_OBJECT_REAL);
}

TEST(Numbers, ThereIsNoExponentRadixOrOtherSpelling) {
  for (const char * text : {"6.02E3", "1e5", "16#FFFE", ".", "+", "-", "--1",
           "+-1", "1.2.3", "1,5", "0x1F", "Infinity", "NaN"}) {
    refused(text, GPDF_DIAG_UNKNOWN_KEYWORD, 0);
  }
}

TEST(Numbers, ARealBeyondADoubleIsRefused) {
  refused("[1" + string(400, '0') + ".0]", GPDF_DIAG_NUMBER_RANGE, 1);
}

TEST(LiteralStrings, KeepBytesAndBalancedParentheses) {
  EXPECT_EQ(string_of("(This is a string)"), "This is a string");
  EXPECT_EQ(string_of("()"), "");
  EXPECT_EQ(string_of("(a (b (c)) *!&}^% d)"), "a (b (c)) *!&}^% d");
  EXPECT_EQ(string_of("(\0\x80\xff)"s), "\0\x80\xff"s);
}

TEST(LiteralStrings, Escapes) {
  EXPECT_EQ(string_of("(\\n\\r\\t\\b\\f\\(\\)\\\\)"), "\n\r\t\b\f()\\");
  EXPECT_EQ(string_of("(\\q\\ \\/)"), "q /");
}

TEST(LiteralStrings, OctalIsOneToThreeDigits) {
  EXPECT_EQ(string_of("(\\245)"), "\xa5");
  EXPECT_EQ(string_of("(\\53)"), "+");
  EXPECT_EQ(string_of("(\\5)"), "\5");
  EXPECT_EQ(string_of("(\\0053)"), "\5" "3");
  EXPECT_EQ(string_of("(\\538)"), "+8");
  EXPECT_EQ(string_of("(\\777)"), "\xff") << "high-order overflow is ignored";
}

TEST(LiteralStrings, AReverseSolidusAtTheEndOfALineJoinsIt) {
  for (const char * eol : {"\n", "\r", "\r\n"}) {
    EXPECT_EQ(string_of("(one \\"s + eol + "two)"), "one two");
  }
  EXPECT_EQ(string_of("(a\\\n\nb)"), "a\nb");
}

TEST(LiteralStrings, AnEndOfLineReadsAsALineFeed) {
  for (const char * eol : {"\n", "\r", "\r\n"}) {
    EXPECT_EQ(string_of("(a"s + eol + "b)"), "a\nb");
  }
  EXPECT_EQ(string_of("(a\n\rb)"), "a\n\nb");
  EXPECT_EQ(string_of("(a\r)"), "a\n");
}

TEST(LiteralStrings, Unterminated) {
  refused("(abc", GPDF_DIAG_UNEXPECTED_END, 0);
  refused("(a(b)", GPDF_DIAG_UNEXPECTED_END, 0);
  refused("[(a\\", GPDF_DIAG_UNEXPECTED_END, 1);
  refused("(\\1", GPDF_DIAG_UNEXPECTED_END, 0);
  refused(")", GPDF_DIAG_UNEXPECTED_TOKEN, 0);
}

TEST(HexStrings, DigitsOfEitherCaseAndWhiteSpace) {
  EXPECT_EQ(string_of("<4E6F762073686D6F7A>"), "Nov shmoz");
  EXPECT_EQ(string_of("<4e6f76>"), "Nov");
  EXPECT_EQ(string_of("<4 E\n6\tF\f7\r6\0>"s), "Nov");
  EXPECT_EQ(string_of("<>"), "");
}

TEST(HexStrings, AMissingLastDigitIsZero) {
  EXPECT_EQ(string_of("<901FA3>"), "\x90\x1f\xa3");
  EXPECT_EQ(string_of("<901FA>"), "\x90\x1f\xa0");
}

TEST(HexStrings, Refused) {
  refused("<4G>", GPDF_DIAG_BAD_HEX_DIGIT, 2);
  refused("<41%>", GPDF_DIAG_BAD_HEX_DIGIT, 3);
  refused("<41", GPDF_DIAG_UNEXPECTED_END, 0);
  refused(">", GPDF_DIAG_UNEXPECTED_TOKEN, 0);
}

TEST(Names, TheExamplesOfTable4) {
  for (const char * n : {"Name1", "ASomewhatLongerName",
           "A;Name_With-Various***Characters?", "1.2", "$$", "@pattern",
           ".notdef"}) {
    EXPECT_EQ(name_of("/"s + n), n);
  }
  EXPECT_EQ(name_of("/Lime#20Green"), "Lime Green");
  EXPECT_EQ(name_of("/paired#28#29parentheses"), "paired()parentheses");
  EXPECT_EQ(name_of("/The_Key_of_F#23_Minor"), "The_Key_of_F#_Minor");
  EXPECT_EQ(name_of("/A#42"), "AB");
  EXPECT_EQ(name_of("/a#2fb"), "a/b");
}

TEST(Names, EmptyAndRawBytes) {
  EXPECT_EQ(name_of("/"), "");
  EXPECT_EQ(clean("[/ /]"), "[/ /]");
  EXPECT_EQ(name_of("/\x80\xff"), "\x80\xff");
}

TEST(Names, ABadEscapeIsKeptAndReported) {
  for (const char * text : {"/a#", "/a#4", "/a#GG", "/a#4G"}) {
    Parse p(text);
    ASSERT_EQ(p.result, GPDF_OK) << text;
    EXPECT_EQ(p.codes(), Codes{GPDF_DIAG_NAME_BAD_ESCAPE}) << text;
    EXPECT_EQ(name_of(text), string(text).substr(1)) << text;
  }
}

TEST(Names, AZeroByteIsKeptAndReported) {
  Parse p("/a#00b");
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(p.codes(), Codes{GPDF_DIAG_NAME_NUL});
  EXPECT_EQ(p.dump(), "/a#00b");
}

TEST(Arrays, HoldAnyObjectsAndNest) {
  EXPECT_EQ(clean("[549 3.14 false (Ralph) /SomeName]"),
      "[549 3.14 false (Ralph) /SomeName]");
  EXPECT_EQ(clean("[[][[1]]]"), "[[] [[1]]]");
}

TEST(Arrays, Refused) {
  refused("[1", GPDF_DIAG_UNEXPECTED_END, 2);
  refused("]", GPDF_DIAG_UNEXPECTED_TOKEN, 0);
  refused("[>>", GPDF_DIAG_UNEXPECTED_TOKEN, 1);
  refused("[{]", GPDF_DIAG_UNEXPECTED_TOKEN, 1);
  refused("}", GPDF_DIAG_UNEXPECTED_TOKEN, 0);
  refused("[obj]", GPDF_DIAG_UNKNOWN_KEYWORD, 1);
  refused("", GPDF_DIAG_UNEXPECTED_END, 0);
}

TEST(Dictionaries, TheExampleOfTheSpecification) {
  EXPECT_EQ(clean("<< /Type /Example /Subtype /DictionaryExample\n"
                  "/Version 0.01 /IntegerItem 12 /StringItem (a string)\n"
                  "/Subdictionary << /Item1 0.4 /Item2 true\n"
                  "/LastItem (not!) /VeryLastItem (OK) >> >>"),
      "<</Type /Example /Subtype /DictionaryExample /Version 0.01 "
      "/IntegerItem 12 /StringItem (a string) /Subdictionary <</Item1 0.4 "
      "/Item2 true /LastItem (not!) /VeryLastItem (OK)>>>>");
}

TEST(Dictionaries, ANullValueIsNoEntry) {
  Parse p("<</A null /B 1>>");
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(gpdf_dictionary_count(p.object()), 2u);
  EXPECT_EQ(gpdf_dictionary_find(p.object(), "A"), nullptr);
  EXPECT_NE(gpdf_dictionary_find(p.object(), "B"), nullptr);
}

TEST(Dictionaries, TheLastOfARepeatedKeyIsUsed) {
  Parse p("<</A 1 /B 2 /#41 3>>");
  ASSERT_EQ(p.result, GPDF_OK);
  int64_t value = 0;
  EXPECT_EQ(p.codes(), Codes{GPDF_DIAG_DUPLICATE_KEY});
  EXPECT_EQ(gpdf_dictionary_count(p.object()), 3u);
  ASSERT_EQ(gpdf_object_integer(
                gpdf_dictionary_find(p.object(), "A"), &value),
      GPDF_OK);
  EXPECT_EQ(value, 3);
}

TEST(Dictionaries, ALastValueOfNullRemovesARepeatedKey) {
  Parse p("<</A 1 /A null>>");
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(gpdf_dictionary_find(p.object(), "A"), nullptr);
}

TEST(Dictionaries, Refused) {
  refused("<<1 2>>", GPDF_DIAG_KEY_NOT_NAME, 2);
  refused("<<(a) 2>>", GPDF_DIAG_KEY_NOT_NAME, 2);
  refused("<<[] 2>>", GPDF_DIAG_KEY_NOT_NAME, 2);
  refused("<</A>>", GPDF_DIAG_UNEXPECTED_TOKEN, 0);
  refused("<</A 1", GPDF_DIAG_UNEXPECTED_END, 6);
  refused("<</A 1]", GPDF_DIAG_UNEXPECTED_TOKEN, 6);
}

TEST(References, NumberGenerationR) {
  Parse p("12 0 R");
  GPDF_Ref ref = {};
  ASSERT_EQ(p.result, GPDF_OK);
  ASSERT_EQ(gpdf_object_reference(p.object(), &ref), GPDF_OK);
  EXPECT_EQ(ref.number, 12u);
  EXPECT_EQ(ref.generation, 0u);
  EXPECT_EQ(clean("[1 0 R 2 3 4 65535 R]"), "[1 0 R 2 3 4 65535 R]");
  EXPECT_EQ(clean("<</K 7 0 R/L 8>>"), "<</K 7 0 R /L 8>>");
  EXPECT_EQ(clean("4294967295 0 R"), "4294967295 0 R");
  EXPECT_EQ(clean("[1 %x\n 2 %y\n R]"), "[1 2 R]");
}

TEST(References, AnythingElseLeavesTheIntegersAlone) {
  EXPECT_EQ(clean("[1 2 3]"), "[1 2 3]");
  EXPECT_EQ(clean("[1 2.0]"), "[1 2.0]");
  for (const char * text : {"1", "1 2", "1 2 RR", "1 (", "1 2 <zz>", "-1 0 R",
           "1 R"}) {
    Parse p(text);
    ASSERT_EQ(p.result, GPDF_OK) << text;
    EXPECT_EQ(gpdf_object_type(p.object()), GPDF_OBJECT_INTEGER) << text;
    EXPECT_EQ(p.parsed.consumed, string(text).find_first_of(' ') == string::npos
            ? string(text).size()
            : string(text).find_first_of(' '))
        << text;
  }
  refused("[1 -0 R]", GPDF_DIAG_UNKNOWN_KEYWORD, 6);
}

TEST(References, OutOfRange) {
  refused("1 65536 R", GPDF_DIAG_NUMBER_RANGE, 0);
  refused("4294967296 0 R", GPDF_DIAG_NUMBER_RANGE, 0);
}

TEST(Parse, ConsumedIsTheEndOfTheObject) {
  Parse p(" << /A 1 >> endobj");
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(p.parsed.consumed, 11u);
}

TEST(Parse, TheArgumentsAreChecked) {
  Parse p;
  GPDF_Parsed out;
  EXPECT_EQ(gpdf_object_parse(nullptr, "1", 1, nullptr, &out),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_parse(p.arena, nullptr, 1, nullptr, &out),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_parse(p.arena, "1", 1, nullptr, nullptr),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_object_parse(p.arena, nullptr, 0, nullptr, &out),
      GPDF_ERR_CORRUPT);
  EXPECT_EQ(gpdf_object_parse(p.arena, "1", 1, nullptr, &out), GPDF_OK);
}

TEST(Indirect, ReadsTheHeaderTheValueAndEndobj) {
  Parse p;
  const string text = "%c\n12 3 obj\n(Brillig)\nendobj\nrest";
  p.indirect(text);
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(p.parsed.ref.number, 12u);
  EXPECT_EQ(p.parsed.ref.generation, 3u);
  EXPECT_EQ(p.dump(), "(Brillig)");
  EXPECT_EQ(p.parsed.consumed, text.find("\nrest"));
  EXPECT_EQ(p.codes(), Codes{});
}

TEST(Indirect, AMissingEndobjIsReported) {
  for (const char * text : {"1 0 obj 5", "1 0 obj 5 2 0 obj", "1 0 obj 5 )",
           "1 0 obj 5 stream\n"}) {
    Parse p;
    p.indirect(text);
    ASSERT_EQ(p.result, GPDF_OK) << text;
    EXPECT_EQ(p.codes(), Codes{GPDF_DIAG_MISSING_ENDOBJ}) << text;
    EXPECT_EQ(p.parsed.consumed, 9u) << text;
  }
}

TEST(Indirect, ABadHeaderIsRefused) {
  for (const char * text : {"0 0 obj 1 endobj", "-1 0 obj 1 endobj",
           "1 -1 obj 1 endobj", "1 65536 obj 1 endobj", "1 0 ob 1 endobj",
           "1 obj 1 endobj", "obj", "", "1.0 0 obj 1 endobj"}) {
    Parse p;
    p.indirect(text);
    EXPECT_EQ(p.result, GPDF_ERR_CORRUPT) << text;
    EXPECT_EQ(p.failure(), GPDF_DIAG_BAD_OBJECT_HEADER) << text;
  }
  Parse p;
  p.indirect("1 0 obj endobj");
  EXPECT_EQ(p.failure(), GPDF_DIAG_UNKNOWN_KEYWORD);
}

namespace {

/** The stored bytes of the stream a text parses to. */
string data_of(const Parse & p) {
  const uint8_t * bytes = nullptr;
  size_t length = 0;
  if (gpdf_stream_data(p.object(), &bytes, &length) != GPDF_OK) {
    return "(not a stream)";
  }
  return string(reinterpret_cast<const char *>(bytes), length);
}

void stream_refused(const string & text, GPDF_Result result,
    GPDF_DiagnosticCode code) {
  Parse p;
  p.indirect(text);
  EXPECT_EQ(p.result, result) << text;
  EXPECT_EQ(p.failure(), code) << text;
}

} // namespace

TEST(Streams, BytesAreThoseTheLengthCounts) {
  for (const char * eol : {"\n", "\r\n"}) {
    Parse p;
    p.indirect("1 0 obj <</Length 5>> stream"s + eol +
        "a\0\r\nb\nendstream endobj"s);
    ASSERT_EQ(p.result, GPDF_OK);
    EXPECT_EQ(p.codes(), Codes{});
    EXPECT_EQ(data_of(p), "a\0\r\nb"s);
    EXPECT_NE(gpdf_dictionary_find(p.object(), "Length"), nullptr);
  }
}

TEST(Streams, MayHoldTheWordEndstreamAndNeedNoEndOfLineBeforeIt) {
  Parse p;
  p.indirect("1 0 obj <</Length 9>>stream\nendstreamendstream\nendobj");
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(data_of(p), "endstream");
  EXPECT_EQ(p.codes(), Codes{});
}

TEST(Streams, ACarriageReturnAloneIsReported) {
  Parse p;
  p.indirect("1 0 obj <</Length 1>> stream\rx\rendstream endobj");
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(data_of(p), "x");
  EXPECT_EQ(p.codes(), Codes{GPDF_DIAG_STREAM_CR});
}

TEST(Streams, Refused) {
  stream_refused("1 0 obj <</Length 1>> stream x\nendstream",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_KEYWORD);
  stream_refused("1 0 obj <</Length 1>> stream",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_KEYWORD);
  stream_refused("1 0 obj <<>> stream\nx\nendstream",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_LENGTH);
  stream_refused("1 0 obj <</Length -1>> stream\nx\nendstream",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_LENGTH);
  stream_refused("1 0 obj <</Length 1.0>> stream\nx\nendstream",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_LENGTH);
  stream_refused("1 0 obj <</Length 100>> stream\nx\nendstream",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_LENGTH);
  stream_refused("1 0 obj <</Length 0>> stream\nx\nendstream",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_END);
  stream_refused("1 0 obj <</Length 1>> stream\nx\nendstreamx",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_END);
  stream_refused("1 0 obj <</Length 1>> stream\nx\nendstr",
      GPDF_ERR_CORRUPT, GPDF_DIAG_STREAM_END);
}

TEST(Streams, AreNotDirectObjects) {
  Parse p("<</Length 1>> stream\nx\nendstream");
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(gpdf_object_type(p.object()), GPDF_OBJECT_DICTIONARY);
  EXPECT_EQ(p.parsed.consumed, 13u);
}

namespace {

GPDF_Result five_for_seven(void * context, GPDF_Ref ref, uint64_t * length) {
  ++*static_cast<int *>(context);
  if (ref.number != 7) {
    return GPDF_ERR_IO;
  }
  *length = 5;
  return GPDF_OK;
}

} // namespace

TEST(Streams, AnIndirectLengthIsResolvedByTheCaller) {
  const string text = "1 0 obj <</Length 7 0 R>> stream\nhello\nendstream "
                      "endobj";
  int calls = 0;
  Parse p;
  p.indirect(text);
  EXPECT_EQ(p.result, GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(p.failure(), GPDF_DIAG_LENGTH_UNRESOLVED);

  p.options.resolve_length = five_for_seven;
  p.options.resolve_context = &calls;
  p.indirect(text);
  ASSERT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(data_of(p), "hello");
  EXPECT_EQ(calls, 1);

  p.indirect("1 0 obj <</Length 8 0 R>> stream\nhello\nendstream endobj");
  EXPECT_EQ(p.result, GPDF_ERR_IO);
  EXPECT_EQ(p.failure(), GPDF_DIAG_LENGTH_UNRESOLVED);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
