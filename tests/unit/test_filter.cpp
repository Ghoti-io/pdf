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
 * The filters: vectors another encoder made, each filter's own rules, what
 * damaged data gives, every bound against a bomb, and every allocation failing.
 */

#include <ghoti.io/compress/compress.h>
#include <ghoti.io/pdf/pdf.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using std::string;
using namespace std::string_literals;
using Codes = std::vector<GPDF_DiagnosticCode>;

namespace {

/** A stream object made from a dictionary's text and its stored bytes. */
struct Stream {
  GPDF_Arena * arena = nullptr;
  const GPDF_Object * object = nullptr;
  Stream(const string & dictionary, const string & data) {
    GPDF_Parsed parsed;
    EXPECT_EQ(gpdf_arena_create(nullptr, &arena), GPDF_OK);
    EXPECT_EQ(gpdf_object_parse(arena, dictionary.data(), dictionary.size(),
                  nullptr, &parsed),
        GPDF_OK)
        << dictionary;
    EXPECT_EQ(gpdf_object_new_stream(
                  arena, parsed.object, data.data(), data.size(), &object),
        GPDF_OK);
  }
  ~Stream() { gpdf_arena_destroy(arena); }
  Stream(const Stream &) = delete;
};

GPDF_Limits defaults() {
  GPDF_Limits l;
  gpdf_limits_default(&l);
  return l;
}

struct Outcome {
  GPDF_Result result = GPDF_ERR_INTERNAL;
  string data;
  GPDF_Decoded decoded = {};
  Codes codes;
};

Outcome decode(const string & dictionary, const string & data,
    GPDF_DecodeOptions options = {}) {
  Stream s(dictionary, data);
  Outcome run;
  GPDF_Diagnostics * diagnostics = nullptr;
  EXPECT_EQ(gpdf_diagnostics_create(nullptr, 20, &diagnostics), GPDF_OK);
  options.diagnostics = diagnostics;
  run.result = gpdf_stream_decode(s.object, &options, &run.decoded);
  if (run.result == GPDF_OK) {
    EXPECT_EQ(run.decoded.data[run.decoded.length], 0);
    run.data.assign(
        reinterpret_cast<const char *>(run.decoded.data), run.decoded.length);
  } else {
    EXPECT_EQ(run.decoded.data, nullptr) << dictionary;
  }
  for (size_t i = 0; i < gpdf_diagnostics_count(diagnostics); i++) {
    run.codes.push_back(gpdf_diagnostics_get(diagnostics, i)->code);
  }
  Outcome out = run;
  out.decoded.data = nullptr;
  out.decoded.parameters = nullptr;
  gpdf_decoded_clear(&run.decoded, options.allocator);
  gpdf_diagnostics_destroy(diagnostics);
  return out;
}

string filtered(const char * name) { return "<</Filter /"s + name + ">>"; }

/** The bytes decode cleanly to `plain`. */
void gives(const char * filter, const string & data, const string & plain) {
  Outcome r = decode(filtered(filter), data);
  EXPECT_EQ(r.result, GPDF_OK) << filter << " " << data;
  EXPECT_EQ(r.data, plain) << filter << " " << data;
  EXPECT_EQ(r.codes, Codes{}) << filter << " " << data;
}

void noted(const char * filter, const string & data, const string & plain,
    GPDF_DiagnosticCode code) {
  Outcome r = decode(filtered(filter), data);
  EXPECT_EQ(r.result, GPDF_OK) << filter << " " << data;
  EXPECT_EQ(r.data, plain) << filter << " " << data;
  EXPECT_EQ(r.codes, Codes{code}) << filter << " " << data;
}

void refused(const string & dictionary, const string & data,
    GPDF_Result result, GPDF_DiagnosticCode code) {
  Outcome r = decode(dictionary, data);
  EXPECT_EQ(r.result, result) << dictionary << " " << data;
  EXPECT_EQ(r.decoded.failure.code, code) << dictionary << " " << data;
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

string file(const string & name) {
  std::ifstream in("tests/data/filters/" + name, std::ios::binary);
  EXPECT_TRUE(in.good()) << name;
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}

} // namespace

TEST(Vectors, WhatGhostscriptEncodedDecodesToWhatItRead) {
  std::istringstream manifest(file("MANIFEST"));
  string line;
  size_t count = 0;
  while (std::getline(manifest, line)) {
    size_t a = line.find('\t');
    size_t b = line.find('\t', a + 1);
    ASSERT_NE(b, string::npos) << line;
    Outcome r = decode(line.substr(b + 1), file(line.substr(0, a)));
    EXPECT_EQ(r.result, GPDF_OK) << line;
    EXPECT_TRUE(r.data == file(line.substr(a + 1, b - a - 1))) << line;
    EXPECT_EQ(r.codes, Codes{}) << line;
    count++;
  }
  EXPECT_EQ(count, 111u);
}

TEST(NoFilter, TheStoredBytesAreTheResult) {
  EXPECT_EQ(decode("<<>>", "a\0b"s).data, "a\0b"s);
  EXPECT_EQ(decode("<</Filter []>>", "x").data, "x");
  EXPECT_EQ(decode("<</Filter null /DecodeParms null>>", "x").data, "x");
  EXPECT_EQ(decode("<<>>", "").result, GPDF_OK);
}

TEST(AsciiHex, Rules) {
  gives("ASCIIHexDecode", "4E6f 76\n2>junk", "Nov ");
  gives("ASCIIHexDecode", "7>", "p");
  gives("ASCIIHexDecode", ">", "");
  noted("ASCIIHexDecode", "41", "A", GPDF_DIAG_FILTER_TRUNCATED);
  noted("ASCIIHexDecode", "4", "@", GPDF_DIAG_FILTER_TRUNCATED);
  refused(filtered("ASCIIHexDecode"), "4G>", GPDF_ERR_CORRUPT,
      GPDF_DIAG_FILTER_DATA);
}

TEST(Ascii85, Rules) {
  gives("ASCII85Decode", "9jqo^~>", "Man ");
  gives("ASCII85Decode", "9j qo\n^ ~\r\n>junk", "Man ");
  gives("ASCII85Decode", "z9jqo~>", "\0\0\0\0Man"s);
  gives("ASCII85Decode", "s8W-!~>", "\xff\xff\xff\xff");
  gives("ASCII85Decode", "9`~>", "M");
  gives("ASCII85Decode", "~>", "");
  noted("ASCII85Decode", "9jqo^", "Man ", GPDF_DIAG_FILTER_TRUNCATED);
  noted("ASCII85Decode", "9jqo^~", "Man ", GPDF_DIAG_FILTER_TRUNCATED);
  for (const char * bad : {"9z~>", "s8W-\"~>", "v~>", "9jqo~x",
           "<~9jqo^~>"}) {
    refused(filtered("ASCII85Decode"), bad, GPDF_ERR_CORRUPT,
        GPDF_DIAG_FILTER_DATA);
  }
}

TEST(Ascii, DamagePartWayKeepsWhatCameBefore) {
  noted("ASCIIHexDecode", "414G", "A", GPDF_DIAG_FILTER_DAMAGED);
  noted("ASCII85Decode", "9jqo^{~>", "Man ", GPDF_DIAG_FILTER_DAMAGED);
  noted("ASCII85Decode", "9jqo^9~>", "Man ", GPDF_DIAG_FILTER_DAMAGED);
}

TEST(RunLength, Rules) {
  gives("RunLengthDecode", "\x02" "abc\x80 junk", "abc");
  gives("RunLengthDecode", "\xfe" "a\x80", "aaa");
  gives("RunLengthDecode", "\x81x\xff" "y\x80", string(128, 'x') + "yy");
  noted("RunLengthDecode", "\x02" "abc", "abc", GPDF_DIAG_FILTER_TRUNCATED);
  noted("RunLengthDecode", "\x05" "ab", "ab", GPDF_DIAG_FILTER_TRUNCATED);
  noted("RunLengthDecode", "\xfe", "", GPDF_DIAG_FILTER_TRUNCATED);
}

TEST(Flate, DamagedDataGivesWhatIsRecovered) {
  string plain;
  for (int i = 0; i < 4000; i++) {
    plain += "line " + std::to_string(i) + "\n";
  }
  const string good = deflated(plain);
  gives("FlateDecode", good, plain);

  Outcome cut = decode(filtered("FlateDecode"), good.substr(0, good.size() / 2));
  ASSERT_EQ(cut.result, GPDF_OK);
  EXPECT_EQ(cut.codes, Codes{GPDF_DIAG_FILTER_TRUNCATED});
  ASSERT_GT(cut.data.size(), plain.size() / 4);
  EXPECT_EQ(cut.data, plain.substr(0, cut.data.size()));

  /* A wrong checksum: every byte is there. */
  string sum = good;
  sum[sum.size() - 1] ^= 1;
  Outcome r = decode(filtered("FlateDecode"), sum);
  ASSERT_EQ(r.result, GPDF_OK);
  EXPECT_EQ(r.data, plain);
  EXPECT_EQ(r.codes.size(), 1u);

  /* The checksum missing altogether. */
  r = decode(filtered("FlateDecode"), good.substr(0, good.size() - 4));
  ASSERT_EQ(r.result, GPDF_OK);
  EXPECT_EQ(r.data, plain);
  EXPECT_EQ(r.codes, Codes{GPDF_DIAG_FILTER_TRUNCATED});

  noted("FlateDecode", "", "", GPDF_DIAG_FILTER_TRUNCATED);
  refused(filtered("FlateDecode"), "this is not zlib at all",
      GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_DATA);
}

TEST(Flate, APresetDictionaryIsDataThatCannotBeDecoded) {
  /* RFC 1950: FDICT is set, and a PDF has nowhere to put the dictionary. */
  for (size_t n : {6u, 16u}) {
    refused(filtered("FlateDecode"), "\x68\x62\x84\xe0" + string(n - 4, 'q'),
        GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_DATA);
  }
}

TEST(Lzw, NoEndCodeStillDecodes) {
  /* The example of 7.4.4.2, whole and without its end code. */
  const string whole = "\x80\x0b\x60\x50\x22\x0c\x0c\x85\x01";
  const string plain = "-----A---B";
  gives("LZWDecode", whole, plain);
  noted("LZWDecode", whole.substr(0, 8), plain, GPDF_DIAG_FILTER_TRUNCATED);
}

TEST(Predictor, PngRowsByHand) {
  /* Three columns; one row of each tag. */
  const string rows = "\x00\x01\x02\x03"
                      "\x01\x01\x01\x01"
                      "\x02\x01\x01\x01"
                      "\x03\x02\x02\x02"
                      "\x04\x01\x01\x01"s;
  Outcome r = decode("<</Filter /FlateDecode /DecodeParms <</Predictor 12 "
                 "/Columns 3>>>>",
      deflated(rows));
  ASSERT_EQ(r.result, GPDF_OK);
  EXPECT_EQ(r.data,
      "\x01\x02\x03\x01\x02\x03\x02\x03\x04\x03\x05\x06\x04\x06\x07"s);
}

TEST(Predictor, APartialRowAndABadTag) {
  const string parms = "<</Filter /FlateDecode /DecodeParms <</Predictor 12 "
                       "/Columns 3>>>>";
  Outcome r = decode(parms, deflated("\x01\x01\x01\x01\x02\x05"s));
  ASSERT_EQ(r.result, GPDF_OK);
  EXPECT_EQ(r.data, "\x01\x02\x03\x06"s);
  EXPECT_EQ(r.codes, Codes{GPDF_DIAG_FILTER_TRUNCATED});

  r = decode(parms, deflated("\x00\x07\x08\x09\x05\x01\x01\x01"s));
  ASSERT_EQ(r.result, GPDF_OK);
  EXPECT_EQ(r.data, "\x07\x08\x09");
  EXPECT_EQ(r.codes, Codes{GPDF_DIAG_FILTER_DAMAGED});

  r = decode("<</Filter /FlateDecode /DecodeParms <</Predictor 2 "
             "/Columns 3>>>>",
      deflated("\x01\x01\x01\x05\x01"s));
  ASSERT_EQ(r.result, GPDF_OK);
  EXPECT_EQ(r.data, "\x01\x02\x03\x05\x06");
  EXPECT_EQ(r.codes, Codes{GPDF_DIAG_FILTER_TRUNCATED});
}

TEST(Predictor, ParametersAreChecked) {
  const string data = deflated("\x00x"s);
  for (const char * p : {"/Predictor 3", "/Predictor 16", "/Predictor -1",
           "/Predictor 12 /Colors 0", "/Predictor 12 /Columns 0",
           "/Predictor 12 /BitsPerComponent 3", "/Predictor 2.0"}) {
    refused("<</Filter /FlateDecode /DecodeParms <<"s + p + ">>>>", data,
        GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_PARAMETERS);
  }
  for (const char * p : {"/Predictor 12 /Columns 4294967296",
           "/Predictor 2 /Colors 4294967295 /Columns 4294967295"}) {
    refused("<</Filter /FlateDecode /DecodeParms <<"s + p + ">>>>", data,
        GPDF_ERR_LIMIT, GPDF_DIAG_LIMIT_RATIO);
  }
  /* Without a predictor the other entries are not read. */
  EXPECT_EQ(decode("<</Filter /FlateDecode /DecodeParms <</Colors 0>>>>", data)
                .result,
      GPDF_OK);
  refused("<</Filter /LZWDecode /DecodeParms <</EarlyChange 2>>>>", "",
      GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_PARAMETERS);
}

TEST(Chain, TheEntriesAreChecked) {
  for (const char * d : {"<</Filter 1>>", "<</Filter [1]>>",
           "<</Filter [null]>>",
           "<</Filter /FlateDecode /DecodeParms 1>>",
           "<</Filter [/FlateDecode] /DecodeParms [1]>>"}) {
    refused(d, "x", GPDF_ERR_CORRUPT, GPDF_DIAG_FILTER_PARAMETERS);
  }
  for (const char * d : {"<</Filter /FL>>", "<</Filter /FlateDecodes>>",
           "<</Filter /BrotliDecode>>"}) {
    refused(d, "x", GPDF_ERR_UNSUPPORTED, GPDF_DIAG_FILTER_UNKNOWN);
  }
  refused("<</F (other.bin)>>", "", GPDF_ERR_UNSUPPORTED,
      GPDF_DIAG_EXTERNAL_STREAM);
  /* A lone dictionary goes with a lone filter, in an array or not. */
  EXPECT_EQ(decode("<</Filter [/LZWDecode] /DecodeParms <</EarlyChange 2>>>>",
                "")
                .result,
      GPDF_ERR_CORRUPT);
  EXPECT_EQ(decode("<</Filter [/ASCIIHexDecode /LZWDecode] "
                   "/DecodeParms <</EarlyChange 2>>>>",
                ">")
                .result,
      GPDF_OK);
}

TEST(Chain, AbbreviationsAreAcceptedAndReported) {
  const struct {
    const char * name;
    string data;
  } cases[] = {{"AHx", "41>"}, {"A85", "5l~>"}, {"RL", "\x00" "A\x80"s},
      {"Fl", deflated("A")}, {"LZW", "\x80\x10\x60\x20"}};
  for (const auto & c : cases) {
    Outcome r = decode(filtered(c.name), c.data);
    EXPECT_EQ(r.result, GPDF_OK) << c.name;
    EXPECT_EQ(r.data, "A") << c.name;
    EXPECT_EQ(r.codes, Codes{GPDF_DIAG_FILTER_ABBREVIATION}) << c.name;
  }
  EXPECT_EQ(decode("<</Filter /CCF>>", "x").decoded.stopped,
      GPDF_FILTER_CCITT_FAX);
  EXPECT_EQ(decode("<</Filter /DCT>>", "x").decoded.stopped, GPDF_FILTER_DCT);
}

TEST(Chain, AnImageFilterStopsTheDecoding) {
  const struct {
    const char * name;
    GPDF_ImageFilter kind;
  } images[] = {{"CCITTFaxDecode", GPDF_FILTER_CCITT_FAX},
      {"DCTDecode", GPDF_FILTER_DCT}, {"JBIG2Decode", GPDF_FILTER_JBIG2},
      {"JPXDecode", GPDF_FILTER_JPX}};
  for (const auto & image : images) {
    Outcome r = decode("<</Filter /"s + image.name + ">>", "raw");
    ASSERT_EQ(r.result, GPDF_OK);
    EXPECT_EQ(r.data, "raw");
    EXPECT_EQ(r.decoded.stopped, image.kind);
    EXPECT_EQ(r.decoded.stopped_index, 0u);
  }
  Stream s("<</Filter [/ASCIIHexDecode /DCTDecode /FlateDecode] "
           "/DecodeParms [null <</ColorTransform 0>> null]>>",
      "4142>");
  GPDF_Decoded out;
  ASSERT_EQ(gpdf_stream_decode(s.object, nullptr, &out), GPDF_OK);
  EXPECT_EQ(string(reinterpret_cast<char *>(out.data), out.length), "AB");
  EXPECT_EQ(out.stopped, GPDF_FILTER_DCT);
  EXPECT_EQ(out.stopped_index, 1u);
  EXPECT_NE(gpdf_dictionary_find(out.parameters, "ColorTransform"), nullptr);
  gpdf_decoded_clear(&out, nullptr);
  EXPECT_EQ(out.data, nullptr);
  EXPECT_EQ(decode("<<>>", "x").decoded.stopped, GPDF_FILTER_NONE);
}

TEST(Chain, OnlyTheIdentityCryptFilterPasses) {
  for (const char * parms : {"null", "<<>>", "<</Name /Identity>>"}) {
    Outcome r = decode("<</Filter [/Crypt /ASCIIHexDecode] /DecodeParms ["s +
            parms + " null]>>",
        "41>");
    EXPECT_EQ(r.result, GPDF_OK) << parms;
    EXPECT_EQ(r.data, "A") << parms;
  }
  for (const char * name : {"StdCF", "Identitz"}) {
    refused("<</Filter /Crypt /DecodeParms <</Name /"s + name + ">>>>", "x",
        GPDF_ERR_UNSUPPORTED, GPDF_DIAG_FILTER_UNKNOWN);
  }
}

namespace {

GPDF_Result resolve(void * context, GPDF_Ref ref, const GPDF_Object ** out) {
  const GPDF_Object * array = static_cast<const GPDF_Object *>(context);
  *out = gpdf_array_get(array, ref.number);
  return *out ? GPDF_OK : GPDF_ERR_IO;
}

} // namespace

TEST(Chain, ReferencesAreFollowedByTheCaller) {
  Stream table("<</T [/ASCIIHexDecode [/LZWDecode] <</EarlyChange 2>> 2]>>", "");
  GPDF_DecodeOptions options = {};
  options.resolve = resolve;
  options.resolve_context = const_cast<GPDF_Object *>(gpdf_dictionary_find(
      gpdf_stream_dictionary(table.object), "T"));
  EXPECT_EQ(decode("<</Filter 0 0 R>>", "41>", options).data, "A");
  EXPECT_EQ(decode("<</Filter [0 0 R]>>", "41>", options).data, "A");
  EXPECT_EQ(decode("<</Filter 1 0 R /DecodeParms 2 0 R>>", "", options).result,
      GPDF_ERR_CORRUPT);
  /* Entry 3 is the number 2: the predictor. */
  Outcome p = decode("<</Filter /FlateDecode /DecodeParms <</Predictor 3 0 R>>>>",
      deflated("\x05"), options);
  EXPECT_EQ(p.result, GPDF_OK);
  EXPECT_EQ(p.data, "\x05");
  Outcome r = decode("<</Filter 9 0 R>>", "41>", options);
  EXPECT_EQ(r.result, GPDF_ERR_IO);
  EXPECT_EQ(r.decoded.failure.code, GPDF_DIAG_FILTER_UNRESOLVED);
  refused("<</Filter 0 0 R>>", "41>", GPDF_ERR_UNSUPPORTED,
      GPDF_DIAG_FILTER_UNRESOLVED);
}

namespace {

void stopped(const string & dictionary, const string & data,
    const GPDF_Limits & limits, GPDF_DiagnosticCode code) {
  GPDF_DecodeOptions options = {};
  options.limits = &limits;
  Outcome r = decode(dictionary, data, options);
  EXPECT_EQ(r.result, GPDF_ERR_LIMIT) << dictionary;
  EXPECT_EQ(r.decoded.failure.code, code) << dictionary;
}

void allowed(const string & dictionary, const string & data,
    const GPDF_Limits & limits, size_t length) {
  GPDF_DecodeOptions options = {};
  options.limits = &limits;
  Outcome r = decode(dictionary, data, options);
  EXPECT_EQ(r.result, GPDF_OK) << dictionary;
  EXPECT_EQ(r.data.size(), length) << dictionary;
}

} // namespace

TEST(Bounds, TheSizeOfAStreamIsExactForEveryFilter) {
  GPDF_Limits l = defaults();
  l.max_stream_bytes = 8;
  const string nine = "123456789";
  const struct {
    const char * filter;
    string eight;
    string nine;
  } cases[] = {
      {"ASCIIHexDecode", "3132333435363738>", "313233343536373839>"},
      {"ASCII85Decode", "zz~>", "zzz~>"},
      {"RunLengthDecode", "\xf9x\x80", "\xf8x\x80"},
      {"FlateDecode", deflated("12345678"), deflated(nine)},
  };
  for (const auto & c : cases) {
    allowed(filtered(c.filter), c.eight, l, 8);
    stopped(filtered(c.filter), c.nine, l, GPDF_DIAG_LIMIT_STREAM);
  }
  allowed("<<>>", "12345678", l, 8);
  stopped("<<>>", nine, l, GPDF_DIAG_LIMIT_STREAM);
}

TEST(Bounds, ABombStopsAtTheCap) {
  const string bomb = deflated(string(8u << 20, '\0'));
  GPDF_Limits l = defaults();
  l.max_stream_bytes = 100000;
  l.max_expansion_ratio = 1000000;
  stopped(filtered("FlateDecode"), bomb, l, GPDF_DIAG_LIMIT_STREAM);
  l = defaults();
  l.max_expansion_ratio = 100;
  stopped(filtered("FlateDecode"), bomb, l, GPDF_DIAG_LIMIT_RATIO);
  l.max_expansion_ratio = 2048;
  allowed(filtered("FlateDecode"), bomb, l, 8u << 20);
}

TEST(Bounds, TheRatioIsOfTheWholeChain) {
  /* Each step alone is within 100 to 1; the two together are not. */
  const string once = deflated(string(1u << 20, '\0'));
  const string twice = deflated(once);
  ASSERT_LT(once.size(), twice.size() * 100);
  ASSERT_GT(1u << 20, twice.size() * 100);
  GPDF_Limits l = defaults();
  l.max_expansion_ratio = 100;
  stopped("<</Filter [/FlateDecode /FlateDecode]>>", twice, l,
      GPDF_DIAG_LIMIT_RATIO);
}

TEST(Bounds, AnIntermediateStepIsBoundedToo) {
  /* The end is small; the middle is not. */
  const string middle(1000, ' ');
  GPDF_Limits l = defaults();
  l.max_stream_bytes = 999;
  stopped("<</Filter [/FlateDecode /ASCIIHexDecode]>>",
      deflated(middle + ">"), l, GPDF_DIAG_LIMIT_STREAM);
}

TEST(Bounds, FiltersInAChain) {
  GPDF_Limits l = defaults();
  l.max_filters = 2;
  allowed("<</Filter [/ASCIIHexDecode /ASCIIHexDecode]>>", "3431>>", l, 1);
  stopped("<</Filter [/ASCIIHexDecode /ASCIIHexDecode /ASCIIHexDecode]>>",
      ">", l, GPDF_DIAG_LIMIT_FILTERS);
}

TEST(Bounds, TheTotalAcrossCalls) {
  GPDF_Limits l = defaults();
  l.max_decoded_bytes = 10;
  uint64_t total = 0;
  GPDF_DecodeOptions options = {};
  options.limits = &l;
  options.decoded_total = &total;
  EXPECT_EQ(decode(filtered("ASCIIHexDecode"), "414243444546>", options).result,
      GPDF_OK);
  EXPECT_EQ(total, 6u);
  Outcome r = decode(filtered("ASCIIHexDecode"), "4142434445>", options);
  EXPECT_EQ(r.result, GPDF_ERR_LIMIT);
  EXPECT_EQ(r.decoded.failure.code, GPDF_DIAG_LIMIT_TOTAL);
  EXPECT_EQ(total, 6u) << "a refusal counts nothing";
  EXPECT_EQ(decode("<<>>", "1234", options).result, GPDF_OK);
  EXPECT_EQ(total, 10u);
  EXPECT_EQ(decode("<<>>", "1", options).decoded.failure.code,
      GPDF_DIAG_LIMIT_TOTAL);
  total = 11;
  EXPECT_EQ(decode("<<>>", "", options).result, GPDF_OK);
  EXPECT_EQ(decode("<<>>", "1", options).result, GPDF_ERR_LIMIT);
  options.decoded_total = nullptr;
  EXPECT_EQ(decode("<<>>", "1234567890", options).result, GPDF_OK);
  EXPECT_EQ(decode("<<>>", "12345678901", options).result, GPDF_ERR_LIMIT);
}

TEST(Arguments, AreChecked) {
  Stream s("<<>>", "x");
  GPDF_Decoded out;
  EXPECT_EQ(gpdf_stream_decode(nullptr, nullptr, &out), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_stream_decode(gpdf_stream_dictionary(s.object), nullptr, &out),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_stream_decode(s.object, nullptr, nullptr), GPDF_ERR_INVALID);
  gpdf_decoded_clear(nullptr, nullptr);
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
  const string plain(100000, 'q');
  /* Flate, then the hex of an LZW stream: every decoder that allocates. */
  const string lzw = "800B6050220C0C8501>";
  const struct {
    const char * dictionary;
    string data;
  } cases[] = {
      {"<</Filter /FlateDecode /DecodeParms <</Predictor 2 /Columns 4>>>>",
          deflated(plain)},
      {"<</Filter [/ASCIIHexDecode /LZWDecode]>>", lzw},
      {"<<>>", plain},
  };
  for (const auto & c : cases) {
    Stream s(c.dictionary, c.data);
    Failing clean;
    GPDF_DecodeOptions options = {};
    options.allocator = &clean.allocator;
    GPDF_Decoded out;
    ASSERT_EQ(gpdf_stream_decode(s.object, &options, &out), GPDF_OK);
    gpdf_decoded_clear(&out, &clean.allocator);
    EXPECT_EQ(clean.live, 0);
    for (long i = 0; i < clean.calls; i++) {
      Failing f;
      f.fail_at = i;
      options.allocator = &f.allocator;
      EXPECT_EQ(gpdf_stream_decode(s.object, &options, &out), GPDF_ERR_OOM)
          << c.dictionary << " allocation " << i;
      EXPECT_EQ(out.data, nullptr);
      EXPECT_EQ(f.live, 0) << c.dictionary << " allocation " << i;
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {

/** The first inline image of `content`, decoded. */
GPDF_Result inline_image(const std::string & content, std::string * out) {
  GPDF_Content * reader = nullptr;
  GPDF_Operation operation = {};
  GPDF_Decoded decoded = {};
  GPDF_Result result = GPDF_ERR_INVALID;
  GPDF_Result made = gpdf_content_create(
      nullptr, nullptr, nullptr, content.data(), content.size(), &reader);
  EXPECT_EQ(made, GPDF_OK);
  if (gpdf_content_next(reader, &operation) == GPDF_OK && operation.image) {
    result = gpdf_inline_image_decode(operation.operands[0], operation.image,
        operation.image_length, nullptr, &decoded);
  }
  if (result == GPDF_OK) {
    out->assign(reinterpret_cast<const char *>(decoded.data), decoded.length);
  }
  gpdf_decoded_clear(&decoded, nullptr);
  gpdf_content_destroy(reader);
  return result;
}

} // namespace

TEST(InlineImage, TheFiltersAreNamedByEitherKey) {
  for (const char * filter : {"/F /AHx", "/Filter /ASCIIHexDecode",
           "/F [/AHx] /DP [null]"}) {
    std::string out;
    EXPECT_EQ(inline_image(
                  "BI " + std::string(filter) + " ID 4142>\nEI", &out),
        GPDF_OK)
        << filter;
    EXPECT_EQ(out, "AB") << filter;
  }
  std::string out;
  EXPECT_EQ(inline_image("BI /W 2 ID AB\nEI", &out), GPDF_OK);
  EXPECT_EQ(out, "AB");
}

TEST(InlineImage, AnImageFilterStopsTheChain) {
  GPDF_Content * reader = nullptr;
  GPDF_Operation operation = {};
  GPDF_Decoded decoded = {};
  const std::string content = "BI /F [/AHx /DCT] /DP [null <</A 1>>] ID 41>\nEI";
  GPDF_Result made = gpdf_content_create(
      nullptr, nullptr, nullptr, content.data(), content.size(), &reader);
  ASSERT_EQ(made, GPDF_OK);
  ASSERT_EQ(gpdf_content_next(reader, &operation), GPDF_OK);
  ASSERT_EQ(gpdf_inline_image_decode(operation.operands[0], operation.image,
                operation.image_length, nullptr, &decoded),
      GPDF_OK);
  EXPECT_EQ(decoded.stopped, GPDF_FILTER_DCT);
  EXPECT_EQ(decoded.length, 1u);
  EXPECT_NE(decoded.parameters, nullptr);
  /* A refused call writes its result too, so the one held goes first. */
  gpdf_decoded_clear(&decoded, nullptr);
  EXPECT_EQ(gpdf_inline_image_decode(nullptr, "", 0, nullptr, &decoded),
      GPDF_ERR_INVALID);
  gpdf_content_destroy(reader);
}
