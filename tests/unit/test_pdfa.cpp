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
 * Checking a document against PDF/A-2.  Each rule is shown a document that
 * breaks it and, where the difference is narrow, one that does not.
 */

#include "../failing.hpp"
#include "../files.hpp"
#include <ghoti.io/pdf/check.h>
#include <set>

using namespace files;

namespace {

/** Content that shows text with the font `F`. */
const string SHOWN = "BT /F 1 Tf (a) Tj ET";

/** A binary comment, which the file builder's header lacks. */
const string BINARY = "%\xE2\xE3\xCF\xD3\n";

/** The rules a file breaks, as "clause-test". */
std::set<string> broken(const string & bytes, GPDF_CheckLevel level = GPDF_CHECK_PDFA_2B) {
  Loaded l(bytes);
  std::set<string> out;
  GPDF_CheckReport * report = nullptr;
  EXPECT_EQ(gpdf_check(l.doc, level, &report), GPDF_OK);
  for (size_t i = 0; i < gpdf_check_finding_count(report); i++) {
    GPDF_CheckFinding f = {};
    EXPECT_EQ(gpdf_check_finding(report, i, &f), GPDF_OK);
    out.insert(string(f.rule->clause) + "-" + std::to_string(f.rule->test));
  }
  gpdf_check_report_destroy(report);
  return out;
}

/** A one-page document: the page's and catalog's extra entries, its content,
 * and objects from number 5 on. */
string page_of(const string & content, const string & resources,
    std::vector<string> more = {}, const string & page = "",
    const string & catalog = "") {
  std::vector<string> objects = {
      "<</Type /Catalog /Pages 2 0 R " + catalog + ">>", PAGES,
      "<</Type /Page /Parent 2 0 R /MediaBox [0 0 200 200] /Contents 4 0 R "
      "/Resources <<" +
          resources + ">> " + page + ">>",
      stream("", content)};
  objects.insert(objects.end(), more.begin(), more.end());
  return file(objects, " /ID [<01> <02>]");
}

/** The same file with that comment after its header, its offsets still true. */
string with_binary(string bytes) {
  bytes.insert(9, BINARY);
  for (size_t at = bytes.find(" 00000 n "); at != string::npos;
      at = bytes.find(" 00000 n ", at + 1)) {
    char moved[16];
    snprintf(moved, sizeof moved, "%010zu",
        static_cast<size_t>(std::stoul(bytes.substr(at - 10, 10))) +
            BINARY.size());
    bytes.replace(at - 10, 10, moved);
  }
  const size_t start = bytes.rfind("startxref\n") + 10;
  const size_t end = bytes.find('\n', start);
  bytes.replace(start, end - start,
      std::to_string(
          std::stoul(bytes.substr(start, end - start)) + BINARY.size()));
  return bytes;
}

bool has(const std::set<string> & rules, const string & rule) {
  return rules.count(rule) != 0;
}

#define BREAKS(document, rule) EXPECT_TRUE(has(broken(document), rule)) << rule
#define KEEPS(document, rule) EXPECT_FALSE(has(broken(document), rule)) << rule

TEST(Pdfa, TheRulesAreListed) {
  const size_t count = gpdf_check_rule_count(GPDF_CHECK_PDFA_2B);
  EXPECT_GT(count, 100u);
  EXPECT_EQ(gpdf_check_rule(GPDF_CHECK_PDFA_2B, count), nullptr);
  std::set<string> names;
  for (size_t i = 0; i < count; i++) {
    const GPDF_CheckRule * r = gpdf_check_rule(GPDF_CHECK_PDFA_2B, i);
    ASSERT_NE(r, nullptr);
    EXPECT_GE(r->test, 1);
    EXPECT_NE(string(r->text), "");
    EXPECT_TRUE(
        names.insert(string(r->clause) + "-" + std::to_string(r->test)).second)
        << r->clause << " " << r->test;
  }
}

TEST(Pdfa, ArgumentsAreChecked) {
  Loaded l(page_of("", ""));
  GPDF_CheckReport * report = nullptr;
  EXPECT_EQ(gpdf_check(nullptr, GPDF_CHECK_PDFA_2B, &report),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_check(l.doc, GPDF_CHECK_LEVEL_COUNT, &report),
      GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_check(l.doc, GPDF_CHECK_PDFA_2B, &report), GPDF_OK);
  GPDF_CheckFinding f;
  EXPECT_EQ(gpdf_check_finding(report, gpdf_check_finding_count(report), &f),
      GPDF_ERR_INVALID);
  const size_t before = gpdf_check_finding_count(report);
  const GPDF_Ref where = {7, 0};
  EXPECT_EQ(gpdf_check_report_add(report, "6.2.11.8", 1, where, 0), GPDF_OK);
  EXPECT_EQ(gpdf_check_report_add(report, "6.2.11.8", 1, where, 0), GPDF_OK);
  EXPECT_EQ(gpdf_check_finding_count(report), before + 1);
  EXPECT_EQ(gpdf_check_report_add(report, "6.2.11.8", 9, where, 0),
      GPDF_ERR_INVALID);
  for (uint32_t i = 0; i < 300; i++) {
    EXPECT_EQ(gpdf_check_report_add(
                  report, "6.2.11.4.1", 1, GPDF_Ref{i + 1, 0}, 0),
        GPDF_OK);
  }
  EXPECT_EQ(gpdf_check_finding_count(report), before + 101);
  gpdf_check_report_destroy(report);
  gpdf_check_report_destroy(nullptr);
}

TEST(Pdfa, HowTheFileIsWritten) {
  const string good = page_of("", "");
  KEEPS(good, "6.1.2-1");
  BREAKS(good, "6.1.2-2");
  string binary = good;
  binary.insert(9, BINARY);
  KEEPS(binary, "6.1.2-2");
  BREAKS(" " + good, "6.1.2-1");
  KEEPS(good, "6.1.3-1");
  BREAKS(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE}), "6.1.3-1");
  KEEPS(good, "6.1.9-1");
  string spaced = good;
  spaced.replace(spaced.find("1 0 obj"), 7, "1  0 obj");
  BREAKS(spaced, "6.1.9-1");
  KEEPS(good, "6.1.4-2");
  string table = good;
  table.replace(table.rfind("xref\n0 "), 7, "xref\n\n0 ");
  BREAKS(table, "6.1.4-2");
  KEEPS(good, "6.1.7.1-1");
  string longer = good;
  longer.replace(longer.find("/Length 0"), 9, "/Length 3");
  BREAKS(longer, "6.1.7.1-1");
  KEEPS(good, "6.1.7.1-2");
  string bare = page_of("q Q", "");
  bare.replace(bare.find("Q\nendstream"), 11, "Qendstream ");
  BREAKS(bare, "6.1.7.1-2");
  BREAKS(page_of("", "", {stream("/F (x)", "")}, "", "/X 5 0 R"), "6.1.7.1-3");
}

TEST(Pdfa, TokensAreWithinTheirLimits) {
  BREAKS(page_of("BT <414> Tj ET", ""), "6.1.6-1");
  BREAKS(page_of("BT <41ZZ> Tj ET", ""), "6.1.6-2");
  KEEPS(page_of("BT <4142> Tj ET", ""), "6.1.6-1");
  /* An inline image's data is not tokens. */
  KEEPS(page_of("BI /W 6 /H 1 /IM true ID <ZZZ> EI", ""), "6.1.6-2");
  BREAKS(page_of("2147483648 0 m", ""), "6.1.13-1");
  KEEPS(page_of("2147483647 -2147483648 m", ""), "6.1.13-1");
  BREAKS(page_of("BT (" + string(32768, 'a') + ") Tj ET", ""), "6.1.13-3");
  KEEPS(page_of("BT (" + string(32767, 'a') + ") Tj ET", ""), "6.1.13-3");
  BREAKS(page_of("/" + string(128, 'n') + " MP", ""), "6.1.13-4");
  KEEPS(page_of("/" + string(127, 'n') + " MP", ""), "6.1.13-4");
  string deep, held;
  for (int i = 0; i < 29; i++) {
    deep += "q ";
  }
  for (int i = 0; i < 28; i++) {
    held += "q ";
  }
  BREAKS(page_of(deep, ""), "6.1.13-8");
  KEEPS(page_of(held, ""), "6.1.13-8");
  BREAKS(page_of("", "", {}, "/CropBox [0 0 2 100]"), "6.1.13-11");
  KEEPS(page_of("", "", {}, "/CropBox [0 0 3 100]"), "6.1.13-11");
}

TEST(Pdfa, OperatorsAndResources) {
  BREAKS(page_of("BX 1 zz EX", ""), "6.2.2-1");
  KEEPS(page_of("BX EX", ""), "6.2.2-1");
  /* A name defined around the stream but not by it; one defined nowhere is
   * no rule of part 2. */
  BREAKS(page_of("/F1 Do", "/XObject <</F1 5 0 R>>",
             {stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1]",
                 "/F1 Do")}),
      "6.2.2-2");
  KEEPS(page_of("/G gs", ""), "6.2.2-2");
  KEEPS(page_of("/G gs", "/ExtGState <</G <<>>>>"), "6.2.2-2");
  BREAKS(page_of("/Perceptually ri", ""), "6.2.6-1");
  KEEPS(page_of("/Perceptual ri", ""), "6.2.6-1");
}

TEST(Pdfa, GraphicsStates) {
  const auto with = [](const string & state) {
    return page_of("/G gs", "/ExtGState <</G <<" + state + ">>>>");
  };
  BREAKS(with("/TR /Identity"), "6.2.5-1");
  BREAKS(with("/TR2 /Identity"), "6.2.5-2");
  KEEPS(with("/TR2 /Default"), "6.2.5-2");
  BREAKS(with("/HTP [0 0]"), "6.2.5-3");
  BREAKS(with("/HT <</HalftoneType 6>>"), "6.2.5-4");
  BREAKS(with("/HT <</HalftoneType 1 /HalftoneName (x)>>"), "6.2.5-5");
  BREAKS(with("/HT <</HalftoneType 1 /TransferFunction /Identity>>"),
      "6.2.5-6");
  BREAKS(with("/HT <</HalftoneType 5 /Cyan <</HalftoneType 1 "
              "/TransferFunction /Identity>>>>"),
      "6.2.5-6");
  BREAKS(with("/HT <</HalftoneType 5 /Spot <</HalftoneType 1>>>>"),
      "6.2.5-6");
  KEEPS(with("/HT <</HalftoneType 5 /Spot <</HalftoneType 1 "
             "/TransferFunction /Identity>> /Black <</HalftoneType 1>>>>"),
      "6.2.5-6");
  BREAKS(with("/BM /Fancy"), "6.2.10-1");
  KEEPS(with("/BM /Multiply"), "6.2.10-1");
  BREAKS(with("/RI /No"), "6.2.6-1");
}

/** A profile header naming a class and a color space. */
string profile(const string & kind, const string & space) {
  string p(128, '\0');
  p[8] = 2;
  p.replace(12, 4, kind);
  p.replace(16, 4, space);
  return stream("/N 3", p);
}

string intent(const string & content, const string & kind = "mntr",
    const string & space = "RGB ", const string & resources = "") {
  return page_of(content, resources,
      {profile(kind, space)}, "",
      "/OutputIntents [<</S /GTS_PDFA1 /DestOutputProfile 5 0 R>>]");
}

TEST(Pdfa, DeviceColorsNeedAMeaning) {
  BREAKS(page_of("1 0 0 rg", ""), "6.2.4.3-2");
  BREAKS(page_of("0 0 0 1 k", ""), "6.2.4.3-3");
  BREAKS(page_of("0 g", ""), "6.2.4.3-4");
  BREAKS(page_of("0 0 5 5 re f", ""), "6.2.4.3-4");
  BREAKS(page_of("BT (x) Tj ET", ""), "6.2.4.3-4");
  KEEPS(page_of("BT 3 Tr (x) Tj ET", ""), "6.2.4.3-4");
  KEEPS(intent("1 0 0 rg 0 g 0 0 5 5 re f"), "6.2.4.3-2");
  KEEPS(intent("0 g 0 0 5 5 re f"), "6.2.4.3-4");
  /* Gray has a meaning under any output intent, a Lab one too. */
  KEEPS(intent("0 g", "mntr", "Lab "), "6.2.4.3-4");
  /* What a soft mask's group paints is never shown. */
  KEEPS(page_of("/G gs",
            "/ExtGState <</G <</SMask <</S /Alpha /G 5 0 R>>>>>>",
            {stream("/Subtype /Form /BBox [0 0 1 1]", "1 0 0 rg")}),
      "6.2.4.3-2");
  BREAKS(intent("0 0 0 1 k"), "6.2.4.3-3");
  KEEPS(intent("0 0 0 1 k", "prtr", "CMYK"), "6.2.4.3-3");
  KEEPS(page_of("1 0 0 rg",
            "/ColorSpace <</DefaultRGB [/CalRGB <</WhitePoint [1 1 1]>>]>>"),
      "6.2.4.3-2");
  KEEPS(intent(""), "6.2.3-1");
  BREAKS(intent("", "scnr"), "6.2.3-1");
  BREAKS(intent("", "mntr", "XYZ "), "6.2.3-1");
  BREAKS(page_of("", "", {profile("mntr", "RGB "), profile("mntr", "RGB ")},
             "",
             "/OutputIntents [<</S /GTS_PDFA1 /DestOutputProfile 5 0 R>>"
             " <</S /GTS_PDFX /DestOutputProfile 6 0 R>>]"),
      "6.2.3-2");
}

TEST(Pdfa, SpotColors) {
  const string tint = "<</FunctionType 2 /Domain [0 1] /N 1>>";
  const auto two = [&](const string & second) {
    return intent("/A cs /B cs", "mntr", "RGB ",
        "/ColorSpace <</A [/Separation /Spot /DeviceRGB " + tint +
            "] /B [/Separation /Spot " + second + " " + tint + "]>>");
  };
  KEEPS(two("/DeviceRGB"), "6.2.4.4-2");
  BREAKS(two("/DeviceGray"), "6.2.4.4-2");
  const auto inks = [&](const string & attributes) {
    return intent("/N cs", "mntr", "RGB ",
        "/ColorSpace <</N [/DeviceN [/Spot /Cyan] /DeviceRGB " + tint + " " +
            attributes + "]>>");
  };
  BREAKS(inks(""), "6.2.4.4-1");
  KEEPS(inks("<</Colorants <</Spot [/Separation /Spot /DeviceRGB " + tint +
            "]>>>>"),
      "6.2.4.4-1");
  BREAKS(intent("/A cs", "mntr", "RGB ",
             "/ColorSpace <</A [/Separation /#ff /DeviceRGB " + tint + "]>>"),
      "6.1.8-1");
}

TEST(Pdfa, Images) {
  const auto with = [](const string & extra) {
    return page_of("/I Do", "/XObject <</I 5 0 R>>",
        {stream("/Subtype /Image /Width 1 /Height 1 /BitsPerComponent 8 "
                "/ColorSpace /DeviceGray " +
                    extra,
            "a")});
  };
  BREAKS(with("/Alternates []"), "6.2.8-1");
  BREAKS(with("/OPI <<>>"), "6.2.8-2");
  BREAKS(with("/Interpolate true"), "6.2.8-3");
  KEEPS(with("/Interpolate false"), "6.2.8-3");
  BREAKS(with("/Intent /Odd"), "6.2.6-1");
  BREAKS(with("/ImageMask true"), "6.2.8-5");
  BREAKS(page_of("/I Do", "/XObject <</I 5 0 R>>",
             {stream("/Subtype /Image /Width 1 /Height 1 /BitsPerComponent 3 "
                     "/ColorSpace /DeviceGray",
                 "a")}),
      "6.2.8-4");
  KEEPS(with(""), "6.2.8-4");
  BREAKS(page_of("BI /W 1 /H 1 /IM true /I true ID a EI", ""), "6.2.8-3");
  BREAKS(page_of("BI /W 1 /H 1 /IM true /F /LZW ID a EI", ""), "6.1.10-1");
  KEEPS(page_of("BI /W 1 /H 1 /IM true /F /Fl ID a EI", ""), "6.1.10-1");
}

/** A JP2 file's header: channels, depth, and color specifications. */
string jp2(int channels, int depth, const std::vector<std::pair<int, int>> & specs) {
  const auto box = [](const string & type, const string & body) {
    const uint32_t n = (uint32_t)body.size() + 8;
    string out = {(char)(n >> 24), (char)(n >> 16), (char)(n >> 8), (char)n};
    return out + type + body;
  };
  string ihdr(14, '\0');
  ihdr[9] = (char)channels;
  ihdr[10] = (char)(depth - 1);
  string header = box("ihdr", ihdr);
  for (const auto & spec : specs) {
    string colr(7, '\0');
    colr[0] = (char)spec.first;
    colr[2] = (char)spec.second;
    colr[6] = 16;
    header += box("colr", colr);
  }
  return box("jP  ", "\r\n\x87\n") + box("jp2h", header);
}

TEST(Pdfa, Jpeg2000) {
  const auto with = [](const string & data) {
    return page_of("/I Do", "/XObject <</I 5 0 R>>",
        {stream("/Subtype /Image /Width 1 /Height 1 /Filter /JPXDecode", data)});
  };
  const string good = with(jp2(3, 8, {{1, 0}}));
  KEEPS(good, "6.2.8.3-1");
  KEEPS(good, "6.2.8.3-3");
  BREAKS(with(jp2(2, 8, {{1, 0}})), "6.2.8.3-1");
  BREAKS(with(jp2(3, 8, {{1, 0}, {1, 0}})), "6.2.8.3-2");
  KEEPS(with(jp2(3, 8, {{1, 1}, {1, 0}})), "6.2.8.3-2");
  BREAKS(with(jp2(3, 8, {{1, 1}, {1, 1}})), "6.2.8.3-2");
  BREAKS(with(jp2(3, 8, {{4, 0}})), "6.2.8.3-3");
  BREAKS(with(jp2(3, 40, {{1, 0}})), "6.2.8.3-5");
}

TEST(Pdfa, XObjects) {
  const auto with = [](const string & extra) {
    return page_of("/F Do", "/XObject <</F 5 0 R>>",
        {stream("/Subtype /Form /BBox [0 0 1 1] " + extra, "")});
  };
  BREAKS(with("/OPI <<>>"), "6.2.9-1");
  BREAKS(with("/Subtype2 /PS"), "6.2.9-1");
  BREAKS(with("/Ref <<>>"), "6.2.9-2");
  BREAKS(page_of("/P Do", "/XObject <</P 5 0 R>>",
             {stream("/Subtype /PS", "")}),
      "6.2.9-3");
}

TEST(Pdfa, TransparencyWithoutAnIntent) {
  const string faded = "/ExtGState <</G <</ca 0.5>>>>";
  const string painted = "/G gs 0 0 1 1 re f";
  BREAKS(page_of(painted, faded), "6.2.10-2");
  KEEPS(page_of(painted, faded, {},
            "/Group <</S /Transparency /CS /DeviceRGB>>"),
      "6.2.10-2");
  KEEPS(intent(painted, "mntr", "RGB ", faded), "6.2.10-2");
  KEEPS(page_of("", ""), "6.2.10-2");
}

TEST(Pdfa, TransparencyIsThatOfWhatIsPainted) {
  const string states = "/ExtGState <</ca <</ca 0.5>> /CA <</CA 0.5>> "
                        "/bm <</BM /Multiply>> /one <</ca 1>> "
                        "/sm <</SMask <</S /Alpha /G 6 0 R>>>> "
                        "/no <</SMask /None>>>> /XObject <</E 5 0 R /S 7 0 R>>";
  const std::vector<string> forms = {
      stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1]", ""),
      stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1] "
             "/Group <</S /Transparency>>",
          ""),
      stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Resources <<>>",
          "0 0 1 1 re S")};
  const auto sheer = [&](const string & content) {
    return has(broken(page_of(content, states, forms)), "6.2.10-2");
  };
  for (const char * content : {"/ca gs", "/CA gs", "/bm gs", "/sm gs",
           "/ca gs 0 0 1 1 re S", "/CA gs 0 0 1 1 re f",
           "/ca gs 0 0 1 1 re n", "/ca gs /one gs 0 0 1 1 re f",
           "/sm gs /no gs 0 0 1 1 re f", "q /ca gs Q 0 0 1 1 re f",
           "/ca gs BT ET", "/ca gs BT 3 Tr () Tj ET",
           "/CA gs BT () Tj ET"}) {
    EXPECT_FALSE(sheer(content)) << content;
  }
  for (const char * content : {"/ca gs 0 0 1 1 re f", "/CA gs 0 0 1 1 re S",
           "/bm gs 0 0 1 1 re f", "/sm gs 0 0 1 1 re S",
           "/ca gs 0 0 1 1 re B", "/ca gs /E Do", "/CA gs /S Do",
           "/ca gs /X sh", "/ca gs BI /W 1 /H 1 /CS /G /BPC 8 ID a EI",
           "/ca gs BT () Tj ET", "/CA gs BT 1 Tr () Tj ET"}) {
    EXPECT_TRUE(sheer(content)) << content;
  }
}

TEST(Pdfa, TheColorPaintedWithUnset) {
  const std::vector<string> forms = {
      stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1]", "0 0 1 1 re f")};
  const auto gray = [&](const string & content, const string & page = "") {
    return has(broken(page_of(content, "/XObject <</F 5 0 R>>", forms, page)),
        "6.2.4.3-4");
  };
  EXPECT_TRUE(gray("/F Do"));
  EXPECT_TRUE(gray("0 0 0 RG /F Do"));
  EXPECT_FALSE(gray("0 0 0 rg /F Do"));
  EXPECT_TRUE(gray("0 0 0 rg BT 1 Tr () Tj ET"));
  EXPECT_TRUE(gray("0 0 0 rg 0 0 1 1 re f",
      "/Annots [<</Subtype /Stamp /F 4 /Rect [0 0 1 1] /AP <</N 5 0 R>>>>]"));
  /* A pattern defined nowhere leaves DeviceGray too. */
  EXPECT_TRUE(gray("/Pattern cs /P scn"));
}

/** A form XObject of the given content and dictionary entries. */
string form_of(const string & content, const string & entries = "") {
  return stream(
      "/Type /XObject /Subtype /Form /BBox [0 0 9 9] " + entries, content);
}

const string CALGRAY = "[/CalGray <</WhitePoint [0.95 1 1.09]>>]";

/** Whether `rule` is broken by painting with the one state, then the other,
 * in either order. */
bool either_way(const string & first, const string & second,
    const string & resources, const std::vector<string> & more,
    const string & rule) {
  const auto found = [&](const string & a, const string & b) {
    return has(broken(page_of("q " + a + " Q q " + b + " Q", resources, more)),
        rule);
  };
  const bool one = found(first, second);
  EXPECT_EQ(found(second, first), one) << first << " | " << second;
  return one;
}

TEST(Pdfa, AFormIsJudgedInEachStateItIsPaintedIn) {
  const string resources =
      "/XObject <</F 5 0 R /O 6 0 R>> /ColorSpace <</CG " + CALGRAY +
      " /K [/ICCBased 7 0 R]>> /ExtGState <</H <</ca 0.5>> "
      "/O <</op true /OP true /OPM 1>> /N <</op false /OP false>>>>";
  const std::vector<string> more = {form_of("0 0 1 1 re f"),
      form_of("/F Do", "/Resources <</XObject <</F 5 0 R>>>>"),
      stream("/N 4", "")};
  const string set = "/CG cs 0.5 sc ";
  for (const string name : {"/F Do", "/O Do"}) {
    EXPECT_FALSE(either_way(
        set + name, set + name, resources, more, "6.2.4.3-4"));
    EXPECT_TRUE(
        either_way(set + name, name, resources, more, "6.2.4.3-4"));
  }
  /* Overprinting and the color space it is of come from the caller too. */
  const string ink = "/K cs 0 0 0 1 sc ";
  EXPECT_FALSE(either_way(ink + "/N gs /F Do", set + "/O gs /F Do", resources,
      more, "6.2.4.2-2"));
  EXPECT_TRUE(either_way(ink + "/N gs /F Do", ink + "/O gs /F Do", resources,
      more, "6.2.4.2-2"));
  /* A device color takes the place of that space. */
  KEEPS(page_of(ink + "/O gs 0 0 0 1 k 0 0 1 1 re f", resources, more),
      "6.2.4.2-2");
  /* Text that is not rendered paints nothing. */
  const std::vector<string> shown = {form_of("BT () Tj ET")};
  EXPECT_FALSE(either_way("BT 3 Tr ET /F Do", "BT 3 Tr ET /F Do",
      "/XObject <</F 5 0 R>>", shown, "6.2.4.3-4"));
  EXPECT_TRUE(either_way("BT 3 Tr ET /F Do", "BT 0 Tr ET /F Do",
      "/XObject <</F 5 0 R>>", shown, "6.2.4.3-4"));
  /* The font in force, by the font it is. */
  const std::vector<string> fonts = {form_of("BT (a) Tj ET"),
      "<</Type /Font /Subtype /TrueType /BaseFont /A /Encoding "
      "/WinAnsiEncoding /FontDescriptor <</Flags 32>>>>",
      "<</Type /Font /Subtype /TrueType /BaseFont /B "
      "/FontDescriptor <</Flags 32>>>>"};
  EXPECT_TRUE(either_way("BT /G 1 Tf ET /F Do", "BT /B 1 Tf ET /F Do",
      "/XObject <</F 5 0 R>> /Font <</G 6 0 R /B 7 0 R>>", fonts,
      "6.2.11.6-2"));
}

TEST(Pdfa, AFormTakesItsCallersResources) {
  const std::vector<string> more = {
      "<</Type /Pages /Parent 2 0 R>>", form_of("0 0 1 1 re f"),
      stream("/Type /XObject /Subtype /Image /Width 1 /Height 1 "
             "/BitsPerComponent 8 /ColorSpace /DeviceGray",
          "a")};
  for (const string name : {"6 0 R", "7 0 R"}) {
    const string plain = "/XObject <</X " + name + ">>";
    const string meant = plain + " /ColorSpace <</DefaultGray " + CALGRAY + ">>";
    for (const bool first : {true, false}) {
      /* A second page, painting the same under other resources. */
      std::vector<string> objects = {
          "<</Type /Catalog /Pages 2 0 R>>",
          "<</Type /Pages /Kids [3 0 R 5 0 R] /Count 2>>",
          "<</Type /Page /Parent 2 0 R /MediaBox [0 0 9 9] /Contents 4 0 R "
          "/Resources <<" +
              (first ? meant : plain) + ">>>>",
          stream("", "/X Do"),
          "<</Type /Page /Parent 2 0 R /MediaBox [0 0 9 9] /Contents 4 0 R "
          "/Resources <<" +
              (first ? plain : meant) + ">>>>",
          more[1], more[2]};
      BREAKS(file(objects, " /ID [<01> <02>]"), "6.2.4.3-4");
    }
  }
}

TEST(Pdfa, TransparencyIsKeptForEachPageAFormIsOn) {
  /* Page 1 has a blending space of its own and page 2 none. */
  const auto two = [](const string & content, const string & resources,
                       const std::vector<string> & more) {
    const string page = "<</Type /Page /Parent 2 0 R /MediaBox [0 0 9 9] "
                        "/Contents 5 0 R /Resources <<" +
        resources + ">> ";
    std::vector<string> objects = {"<</Type /Catalog /Pages 2 0 R>>",
        "<</Type /Pages /Kids [3 0 R 4 0 R] /Count 2>>",
        page + "/Group <</S /Transparency /CS /DeviceGray>>>>", page + ">>",
        stream("", content)};
    objects.insert(objects.end(), more.begin(), more.end());
    return file(objects, " /ID [<01> <02>]");
  };
  const string held = "/Resources <</ExtGState <</H <</ca 0.5>>>>>>";
  BREAKS(two("/F Do", "/XObject <</F 6 0 R>>",
             {form_of("/H gs 0 0 1 1 re f", held)}),
      "6.2.10-2");
  BREAKS(two("/Pattern cs /P scn 0 0 1 1 re f", "/Pattern <</P 6 0 R>>",
             {stream("/Type /Pattern /PatternType 1 /PaintType 1 /TilingType 1 "
                     "/BBox [0 0 1 1] /XStep 1 /YStep 1 " +
                      held,
                 "/H gs 0 0 1 1 re f")}),
      "6.2.10-2");
}

TEST(Pdfa, AnImageMaskPaintsTheCurrentColor) {
  const std::vector<string> mask = {stream(
      "/Type /XObject /Subtype /Image /Width 1 /Height 1 /ImageMask true", "a")};
  BREAKS(page_of("/I Do", "/XObject <</I 5 0 R>>", mask), "6.2.4.3-4");
  KEEPS(page_of("0 0 0 rg /I Do", "/XObject <</I 5 0 R>>", mask), "6.2.4.3-4");
  BREAKS(page_of("BI /W 1 /H 1 /IM true ID a EI", ""), "6.2.4.3-4");
}

TEST(Pdfa, FormsThatPaintOneAnotherWithoutEnd) {
  /* Itself, in a state it was not yet painted in. */
  BREAKS(page_of("/CG cs 0.5 sc /F Do",
             "/XObject <</F 5 0 R>> /ColorSpace <</CG " + CALGRAY + ">>",
             {form_of("/F Do 0 0 1 1 re f /F Do",
                 "/Resources <</XObject <</F 5 0 R>>>>")}),
      "6.6.2.1-1");
  /* A chain longer than the stack would take. */
  std::vector<string> chain;
  for (int i = 0; i < 20000; i++) {
    chain.push_back(form_of("/F Do",
        "/Resources <</XObject <</F " + std::to_string(6 + i) + " 0 R>>>>"));
  }
  chain.push_back(form_of("0 0 1 1 re f"));
  BREAKS(page_of("/F Do", "/XObject <</F 5 0 R>>", chain), "6.6.2.1-1");
}

TEST(Pdfa, Fonts) {
  const auto with = [](const string & font, std::vector<string> more = {}) {
    std::vector<string> objects = {"<<" + font + ">>"};
    objects.insert(objects.end(), more.begin(), more.end());
    return page_of(SHOWN, "/Font <</F 5 0 R>>", objects);
  };
  const string truetype = "/Type /Font /Subtype /TrueType /BaseFont /A "
                          "/FontDescriptor <</Flags 32>>";
  BREAKS(with(truetype), "6.2.11.6-2");
  KEEPS(with(truetype + " /Encoding /WinAnsiEncoding"), "6.2.11.6-2");
  KEEPS(with(truetype + " /Encoding <</BaseEncoding /MacRomanEncoding>>"),
      "6.2.11.6-2");
  BREAKS(with("/Type /Font /Subtype /TrueType /FontDescriptor <</Flags 4>> "
              "/Encoding /WinAnsiEncoding"),
      "6.2.11.6-3");
  const string composite = "/Type /Font /Subtype /Type0 /DescendantFonts "
                           "[<</Subtype /CIDFontType2 /FontDescriptor "
                           "<</FontFile2 6 0 R>>>>] /Encoding ";
  BREAKS(with(composite + "/Identity-H", {stream("", "")}), "6.2.11.3.2-1");
  BREAKS(with(composite + "/Nobody-H", {stream("", "")}), "6.2.11.3.3-1");
  BREAKS(with(composite + "6 0 R",
             {stream("/Type /CMap /WMode 1", "/WMode 0 def")}),
      "6.2.11.3.3-2");
  BREAKS(with(composite + "6 0 R", {stream("/UseCMap /Other", "")}),
      "6.2.11.3.3-3");
  /* A CMap used by a name not predefined is not embedded either. */
  BREAKS(with(composite + "6 0 R", {stream("/UseCMap /Other", "")}),
      "6.2.11.3.3-1");
  KEEPS(with(composite + "6 0 R", {stream("/UseCMap /90ms-RKSJ-H", "")}),
      "6.2.11.3.3-1");
  BREAKS(with(composite + "6 0 R",
             {stream("", "1 begincidrange <0000> <00ff> 65300 endcidrange")}),
      "6.1.13-10");
  KEEPS(with(composite + "6 0 R",
            {stream("", "1 begincidrange <0000> <00ff> 65280 endcidrange")}),
      "6.1.13-10");
}

TEST(Pdfa, AFontIsReadWhenShownWith) {
  const string bare = "<</Type /Font /Subtype /Type1 /BaseFont /A>>";
  const auto with = [&](const string & content, const string & more = "") {
    return page_of(content, "/Font <</F 5 0 R>>" + more, {bare});
  };
  BREAKS(with("BT /F 1 Tf (a) Tj ET"), "6.2.11.2-4");
  BREAKS(with("BT /F 1 Tf 3 Tr [(a)] TJ ET"), "6.2.11.2-4");
  KEEPS(with("BT /F 1 Tf ET"), "6.2.11.2-4");
  /* A form takes the font in force where it is painted. */
  BREAKS(page_of("BT /F 1 Tf ET /X Do",
             "/Font <</F 5 0 R>> /XObject <</X 6 0 R>>",
             {bare, stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1]",
                        "BT (a) Tj ET")}),
      "6.2.11.2-4");
  /* A graphics state may select the font. */
  BREAKS(with("/G gs BT (a) Tj ET", " /ExtGState <</G <</Font [5 0 R 1]>>>>"),
      "6.2.11.2-4");
}

TEST(Pdfa, TypeThreeGlyphs) {
  /* `a` draws `first`, `b` paints a plain square. */
  const auto with = [](const string & content, const string & first) {
    return page_of(content, "/Font <</F 5 0 R>>",
        {"<</Type /Font /Subtype /Type3 /FontBBox [0 0 1 1] "
         "/FontMatrix [1 0 0 1 0 0] /FirstChar 97 /LastChar 98 /Widths [1 1] "
         "/CharProcs <</one 6 0 R /two 7 0 R>> "
         "/Encoding <</Differences [97 /one /two]>> "
         "/Resources <</ExtGState <</G <</ca 0.5>>>>>>>>",
            stream("", first), stream("", "1 0 d0 0 0 1 1 re f")});
  };
  const string sheer = "1 0 d0 /G gs 0 0 1 1 re f";
  BREAKS(with("BT /F 1 Tf (a) Tj ET", sheer), "6.2.10-2");
  BREAKS(with("BT /F 1 Tf [(b) 1 (ba)] TJ ET", sheer), "6.2.10-2");
  KEEPS(with("BT /F 1 Tf (b) Tj ET", sheer), "6.2.10-2");
  KEEPS(with("BT /F 1 Tf 3 Tr (a) Tj ET", sheer), "6.2.10-2");
  /* A glyph paints in the state its text is shown in. */
  const string line = "1 0 d0 0 0 1 1 re S";
  const string fill = "/CG cs 0.5 sc ";
  const auto lined = [&](const string & content) {
    return has(
        broken(page_of(content,
            "/Font <</F 5 0 R>> /ColorSpace <</CG " + CALGRAY + ">>",
            {"<</Type /Font /Subtype /Type3 /FontBBox [0 0 1 1] "
             "/FontMatrix [1 0 0 1 0 0] /FirstChar 97 /LastChar 97 "
             "/Widths [1] /CharProcs <</one 6 0 R>> "
             "/Encoding <</Differences [97 /one]>> /Resources <<>>>>",
                stream("", line)})),
        "6.2.4.3-4");
  };
  EXPECT_TRUE(lined(fill + "BT /F 1 Tf (a) Tj ET"));
  EXPECT_FALSE(lined(fill + "/CG CS 0.5 SC BT /F 1 Tf (a) Tj ET"));
  EXPECT_TRUE(lined(fill + "q /CG CS 0.5 SC BT /F 1 Tf (a) Tj ET Q "
                           "BT /F 1 Tf (a) Tj ET"));
  EXPECT_FALSE(lined(fill + "BT /F 1 Tf 3 Tr (a) Tj ET"));
  /* The colors of a glyph begun with `d1` are not its own. */
  const string color = " 1 0 0 0 k 1 0 0 rg /Bad ri 0 0 1 1 re f";
  const string shown = "BT /F 1 Tf (a) Tj ET";
  BREAKS(with(shown, "1 0 d0" + color), "6.2.4.3-3");
  KEEPS(with(shown, "1 0 0 0 1 1 d1" + color), "6.2.4.3-3");
  KEEPS(with(shown, "1 0 0 0 1 1 d1" + color), "6.2.4.3-2");
  KEEPS(with(shown, "1 0 0 0 1 1 d1" + color), "6.2.6-1");
  BREAKS(with(shown, "1 0 0 0 1 1 d1 1 2 nonsense"), "6.2.2-1");
}

/** A linearized file, its two trailers holding the IDs given. */
string linearized(const string & first, const string & main) {
  const auto written = [](const string & id) {
    return id.empty() ? string() : " /ID [<" + id + "> <02>]";
  };
  string out = file({"<</Linearized 1 /L 0000000000>>",
                        "<</Type /Catalog /Pages 3 0 R>>",
                        "<</Type /Pages /Kids [] /Count 0>>"},
      written(main) + " /Root 2 0 R");
  const size_t previous = out.rfind("xref\n0 ");
  const size_t at = out.size();
  out += "xref\n0 1\n0000000000 65535 f \ntrailer\n<</Size 4 /Root 2 0 R "
         "/Prev " +
      std::to_string(previous) + written(first) + ">>\nstartxref\n" +
      std::to_string(at) + "\n%%EOF\n";
  char length[24];
  snprintf(length, sizeof length, "%010zu", out.size());
  out.replace(out.find("/L 0000000000") + 3, 10, length);
  return out;
}

TEST(Pdfa, ALinearizedFileHasOneId) {
  const auto at1b = [](const string & bytes) {
    return has(broken(bytes, GPDF_CHECK_PDFA_1B), "6.1.3-4");
  };
  EXPECT_FALSE(at1b(linearized("01", "01")));
  EXPECT_TRUE(at1b(linearized("01", "03")));
  EXPECT_TRUE(at1b(linearized("", "03")));
  EXPECT_FALSE(at1b(linearized("01", "")));
  /* Appended to, it is no longer linearized. */
  EXPECT_FALSE(at1b(linearized("01", "03") + "\n"));
}

TEST(Pdfa, ThreeDArtwork) {
  const auto with = [](const string & entry, const string & space) {
    return page_of("", "",
        {stream("/Type /3D /Subtype /U3D /ColorSpace " + space, "x")},
        "/Annots [<</Subtype /3D /F 4 /Rect [0 0 0 0] " + entry + ">>]");
  };
  BREAKS(with("/3DD 5 0 R", "/DeviceRGB"), "6.2.4.3-2");
  BREAKS(with("/3DD <</Type /3DRef /3DD 5 0 R>>", "/DeviceRGB"), "6.2.4.3-2");
  BREAKS(with("/3DD 5 0 R", "[/DeviceCMYK]"), "6.2.4.3-3");
}

TEST(Pdfa, WhatEmbedsAFile) {
  const auto at1b = [](const string & bytes) {
    return has(broken(bytes, GPDF_CHECK_PDFA_1B), "6.1.11-1");
  };
  const string content = stream("/Type /EmbeddedFile", "x");
  const auto with = [&](const string & specification) {
    return page_of("", "", {"<<" + specification + ">>", content}, "",
        "/X 5 0 R");
  };
  EXPECT_TRUE(at1b(with("/Type /FileSpec /EF <</F 6 0 R>>")));
  EXPECT_TRUE(at1b(with("/EF <</UF 6 0 R>>")));
  EXPECT_TRUE(at1b(with("/Type /Filespec /EF <<>>")));
  /* A resource called `EF` embeds nothing. */
  const string resource = page_of("", "/Font <</EF 5 0 R>>",
      {"<</Type /Font /Subtype /Type1 /BaseFont /Helvetica>>"});
  EXPECT_FALSE(at1b(resource));
  KEEPS(resource, "6.8-2");
  BREAKS(with("/EF <</F 6 0 R>>"), "6.8-2");
}

TEST(Pdfa, SpaceBeforeAnObject) {
  /* A space goes in before the second object, whose entry then points at it;
   * the offsets after it move on by one. */
  string out = page_of("", "");
  const size_t at = out.find("2 0 obj");
  out.insert(at, " ");
  for (size_t entry = out.find(" 00000 n "); entry != string::npos;
      entry = out.find(" 00000 n ", entry + 1)) {
    const size_t offset = std::stoul(out.substr(entry - 10, 10));
    if (offset > at) {
      char moved[24];
      snprintf(moved, sizeof moved, "%010zu", offset + 1);
      out.replace(entry - 10, 10, moved);
    }
  }
  const size_t start = out.rfind("startxref\n") + 10;
  const size_t end = out.find('\n', start);
  out.replace(start, end - start,
      std::to_string(std::stoul(out.substr(start, end - start)) + 1));
  BREAKS(out, "6.1.9-1");
  KEEPS(page_of("", ""), "6.1.9-1");
}

TEST(Pdfa, Annotations) {
  const auto with = [](const string & annotation) {
    return page_of("", "",
        {"<<" + annotation + ">>", stream("/Subtype /Form /BBox [0 0 1 1]", "")},
        "/Annots [5 0 R]");
  };
  const string square = "/Subtype /Square /Rect [0 0 5 5] ";
  BREAKS(with("/Subtype /Sound /Rect [0 0 0 0] /F 4"), "6.3.1-1");
  BREAKS(with(square + "/AP <</N 6 0 R>>"), "6.3.2-1");
  BREAKS(with(square + "/F 6 /AP <</N 6 0 R>>"), "6.3.2-2");
  BREAKS(with(square + "/F 0 /AP <</N 6 0 R>>"), "6.3.2-2");
  KEEPS(with(square + "/F 4 /AP <</N 6 0 R>>"), "6.3.2-2");
  BREAKS(with(square + "/F 4"), "6.3.3-1");
  KEEPS(with("/Subtype /Square /Rect [5 5 5 5] /F 4"), "6.3.3-1");
  KEEPS(with("/Subtype /Link /Rect [0 0 5 5] /F 4"), "6.3.3-1");
  KEEPS(with("/Subtype /Popup /Rect [0 0 5 5]"), "6.3.2-1");
  BREAKS(with(square + "/F 4 /AP <</N 6 0 R /D 6 0 R>>"), "6.3.3-2");
  BREAKS(with("/Subtype /Widget /FT /Btn /Rect [0 0 5 5] /F 4 "
              "/AP <</N 6 0 R>>"),
      "6.3.3-3");
  KEEPS(with("/Subtype /Widget /FT /Btn /Rect [0 0 5 5] /F 4 "
             "/AP <</N <</On 6 0 R>>>>"),
      "6.3.3-3");
  BREAKS(with("/Subtype /Widget /Rect [0 0 0 0] /F 4 /A <</S /GoTo>>"),
      "6.4.1-1");
  /* A field that is also its widget is told of once. */
  KEEPS(page_of("", "",
            {"<</Subtype /Widget /Rect [0 0 0 0] /F 4 /A <</S /GoTo>>>>"}, "",
            "/AcroForm <</Fields [5 0 R]>>"),
      "6.4.1-2");
  BREAKS(with("/Subtype /Link /Rect [0 0 5 5] /F 4 /A <</S /Launch>>"),
      "6.5.1-1");
  BREAKS(with("/Subtype /Link /Rect [0 0 5 5] /F 4 /A <</S /Named /N /Quit>>"),
      "6.5.1-2");
  BREAKS(with("/Subtype /Link /Rect [0 0 5 5] /F 4 "
              "/A <</S /GoTo /Next <</S /JavaScript>>>>"),
      "6.5.1-1");
  KEEPS(with("/Subtype /Link /Rect [0 0 5 5] /F 4 /A <</S /GoTo>>"),
      "6.5.1-1");
}

TEST(Pdfa, TheCatalog) {
  const auto with = [](const string & catalog, std::vector<string> more = {}) {
    return page_of("", "", more, "", catalog);
  };
  BREAKS(with("/AA <</WC <</S /JavaScript>>>>"), "6.5.2-1");
  BREAKS(with("/AA <</WC <</S /JavaScript>>>>"), "6.5.1-1");
  BREAKS(page_of("", "", {}, "/AA <<>>"), "6.5.2-2");
  BREAKS(with("/OpenAction <</S /Launch>>"), "6.5.1-1");
  BREAKS(with("/Outlines <</First 5 0 R>>",
             {"<</Title (a) /Next 6 0 R>>",
                 "<</Title (b) /A <</S /Launch>>>>"}),
      "6.5.1-1");
  BREAKS(with("/NeedsRendering true"), "6.4.2-2");
  BREAKS(with("/AcroForm <</XFA []>>"), "6.4.2-1");
  BREAKS(with("/AcroForm <</NeedAppearances true>>"), "6.4.1-3");
  BREAKS(with("/AcroForm <</Fields [<</T (a) /A <</S /GoTo>>>>]>>"),
      "6.4.1-2");
  BREAKS(with("/AcroForm <</Fields [<</Kids [<</T (a) /AA <<>>>>]>>]>>"),
      "6.4.1-2");
  BREAKS(with("/Perms <</UR <<>>>>"), "6.1.12-1");
  KEEPS(with("/Perms <</UR3 <<>>>>"), "6.1.12-1");
  BREAKS(with("/Perms <</DocMDP <</Reference [<</DigestMethod /MD5>>]>>>>"),
      "6.1.12-2");
}

/** A packet with the identification and `body`, after `header`. */
string packet(const string & body,
    const string & header = "<?xpacket begin=\"\" id=\"W5M0\"?>") {
  return header +
      "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf="
      "\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
      "<rdf:Description rdf:about=\"\" "
      "xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\" pdfaid:part=\"2\" "
      "pdfaid:conformance=\"B\"/>" +
      body + "</rdf:RDF></x:xmpmeta><?xpacket end=\"w\"?>";
}

/** A document whose catalog's metadata is `xmp`. */
string described(const string & xmp) {
  return page_of("", "", {stream("/Type /Metadata /Subtype /XML", xmp)}, "",
      "/Metadata 5 0 R");
}

/** The rules about metadata that a file breaks. */
std::set<string> about_metadata(const string & bytes) {
  std::set<string> out;
  for (const string & rule : broken(bytes)) {
    if (rule.compare(0, 4, "6.6.") == 0) {
      out.insert(rule);
    }
  }
  return out;
}

/** A description of the properties of one schema. */
string of(const string & uri, const string & properties) {
  return "<rdf:Description rdf:about=\"\" xmlns:p=\"" + uri + "\">" +
      properties + "</rdf:Description>";
}

const string DC = "http://purl.org/dc/elements/1.1/";
const string XAP = "http://ns.adobe.com/xap/1.0/";

/** One property `p:name` of a schema, holding `value`. */
string held(const string & uri, const string & name, const string & value) {
  return described(
      packet(of(uri, "<p:" + name + ">" + value + "</p:" + name + ">")));
}

string array(const string & kind, const string & items) {
  return "<rdf:" + kind + ">" + items + "</rdf:" + kind + ">";
}

string item(const string & value) {
  return "<rdf:li>" + value + "</rdf:li>";
}

TEST(Pdfa, TheMetadataStreamIsXmp) {
  const string good = described(packet(""));
  EXPECT_EQ(about_metadata(good), std::set<string>());
  BREAKS(described(packet("", "<?xpacket begin=\"\" bytes=\"9\"?>")),
      "6.6.2.1-2");
  BREAKS(described(packet("", "<?xpacket begin=\"\" encoding=\"a\"?>")),
      "6.6.2.1-3");
  KEEPS(described(packet("", "<?xpacket begin=\"bytes=\" id=\"encoding\"?>")),
      "6.6.2.1-2");
  BREAKS(described("junk<"), "6.6.2.1-4");
  BREAKS(described("junk<"), "6.6.2.1-5");
  BREAKS(described("junk<"), "6.6.4-1");
  BREAKS(described("<!DOCTYPE x>" + packet("", "")), "6.6.2.1-4");
  BREAKS(described(packet(of(DC, "<![CDATA[x]]>"))), "6.6.2.1-4");
  BREAKS(described(packet(of(DC, "<p:source>a</p:source><p:source/>"))),
      "6.6.2.1-4");
  BREAKS(described("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"/>"), "6.6.2.1-5");
  KEEPS(described("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"/>"), "6.6.2.1-4");
  string wide = "\xFF\xFE";
  for (const char c : packet("", "")) {
    wide += c;
    wide += '\0';
  }
  BREAKS(described(wide), "6.6.2.1-5");
  KEEPS(described(wide), "6.6.2.1-4");
}

TEST(Pdfa, PropertiesAreOfKnownSchemasAndTypes) {
  KEEPS(held(DC, "source", "a"), "6.6.2.3.1-1");
  BREAKS(held(DC, "nothing", "a"), "6.6.2.3.1-1");
  BREAKS(held(DC, "nothing", "a"), "6.6.2.3.1-2");
  BREAKS(held("urn:z/", "source", "a"), "6.6.2.3.1-1");
  KEEPS(held("http://purl.org/dc/1.1/", "source", "a"), "6.6.2.3.1-1");
  BREAKS(held(DC, "source", array("Bag", item("a"))), "6.6.2.3.1-2");
  KEEPS(held(DC, "subject", array("Bag", item("a"))), "6.6.2.3.1-2");
  BREAKS(held(DC, "subject", array("Seq", item("a"))), "6.6.2.3.1-2");
  BREAKS(held(DC, "subject", "a"), "6.6.2.3.1-2");
  KEEPS(held(DC, "title",
            array("Alt", "<rdf:li xml:lang=\"x-default\">a</rdf:li>")),
      "6.6.2.3.1-2");
  BREAKS(held(DC, "title", array("Alt", item("a"))), "6.6.2.3.1-2");
  for (const char * good : {"", "2004", "2004-01-02T03:04:05.5+01:00",
           "2004-01-02T1234"}) {
    KEEPS(held(XAP, "CreateDate", good), "6.6.2.3.1-2");
  }
  for (const char * bad : {"2004-01-02Z", "2004T03", "2004-", "x",
           "2004-01-02T03:04Zx"}) {
    BREAKS(held(XAP, "CreateDate", bad), "6.6.2.3.1-2");
  }
  KEEPS(held(XAP, "Rating", "-1.5"), "6.6.2.3.1-2");
  BREAKS(held(XAP, "Rating", "1e3"), "6.6.2.3.1-2");
  const string media = "http://ns.adobe.com/xap/1.0/mm/";
  const auto from = [&](const string & field) {
    return held(media, "DerivedFrom",
        "<rdf:Description xmlns:r=\"http://ns.adobe.com/xap/1.0/sType/"
        "ResourceRef#\">" +
            field + "</rdf:Description>");
  };
  KEEPS(from("<r:instanceID>a</r:instanceID>"), "6.6.2.3.1-2");
  BREAKS(from("<r:nothing>a</r:nothing>"), "6.6.2.3.1-2");
  BREAKS(from("<p:instanceID>a</p:instanceID>"), "6.6.2.3.1-2");
}

/** The namespaces of a schema description. */
const string DESCRIBING =
    "xmlns:pdfaExtension=\"http://www.aiim.org/pdfa/ns/extension/\" "
    "xmlns:pdfaSchema=\"http://www.aiim.org/pdfa/ns/schema#\" "
    "xmlns:pdfaProperty=\"http://www.aiim.org/pdfa/ns/property#\" "
    "xmlns:pdfaType=\"http://www.aiim.org/pdfa/ns/type#\" "
    "xmlns:pdfaField=\"http://www.aiim.org/pdfa/ns/field#\"";

string element(const string & name, const string & value) {
  return "<" + name + ">" + value + "</" + name + ">";
}

string structure(const string & fields) {
  return "<rdf:li rdf:parseType=\"Resource\">" + fields + "</rdf:li>";
}

/** A description of the property `name` of a type. */
string property_as(const string & type, const string & name = "n") {
  return structure(element("pdfaProperty:name", name) +
      element("pdfaProperty:valueType", type) +
      element("pdfaProperty:category", "external") +
      element("pdfaProperty:description", "d"));
}

/** A schema of `urn:z/` with these properties and value types. */
string schema(const string & properties, const string & types = "") {
  return structure(element("pdfaSchema:namespaceURI", "urn:z/") +
      element("pdfaSchema:prefix", "p") + element("pdfaSchema:schema", "s") +
      element("pdfaSchema:property", array("Seq", properties)) +
      (types.empty() ? ""
                     : element("pdfaSchema:valueType", array("Seq", types))));
}

string schemas(const string & entries, const string & kind = "Bag") {
  return "<rdf:Description rdf:about=\"\" " + DESCRIBING + ">" +
      element("pdfaExtension:schemas", array(kind, entries)) +
      "</rdf:Description>";
}

string uses(const string & value) {
  return of("urn:z/", "<p:n>" + value + "</p:n>");
}

TEST(Pdfa, ExtensionSchemasDescribeProperties) {
  const auto with = [](const string & description, const string & value) {
    return described(packet(description + uses(value)));
  };
  const string integer = schemas(schema(property_as("Integer")));
  EXPECT_EQ(about_metadata(with(integer, "1")), std::set<string>());
  BREAKS(with(integer, "a"), "6.6.2.3.1-2");
  KEEPS(with(integer, "a"), "6.6.2.3.1-1");
  KEEPS(with(schemas(schema(property_as("open Choice of Integer"))), "1"),
      "6.6.2.3.1-2");
  BREAKS(with(schemas(schema(property_as("seq Integer"))), "1"),
      "6.6.2.3.1-2");
  BREAKS(with(schemas(schema(property_as("string"))), "1"), "6.6.2.3.3-8");
  BREAKS(with(schemas(schema(property_as("string"))), "1"), "6.6.2.3.1-1");
  BREAKS(with(schemas(schema(property_as("Integer")), "Seq"), "1"),
      "6.6.2.3.3-1");
  /* The later of two descriptions of a schema is the one. */
  KEEPS(with(schemas(schema(property_as("Integer")) +
                 schema(property_as("Text"))),
            "a"),
      "6.6.2.3.1-2");
  BREAKS(with(schemas(schema(property_as("Integer")) +
                  schema(property_as("Text", "m"))),
             "1"),
      "6.6.2.3.1-1");

  const string empty = schemas(structure(""));
  for (int test = 2; test <= 4; test++) {
    BREAKS(with(empty, "1"), "6.6.2.3.3-" + std::to_string(test));
  }
  const string loose = schemas(schema(item("a"), item("b")));
  for (int test = 7; test <= 14; test++) {
    BREAKS(with(loose, "1"), "6.6.2.3.3-" + std::to_string(test));
  }
  BREAKS(with(schemas(structure(element("pdfaSchema:property", "a") +
                  element("pdfaSchema:valueType", "b"))),
             "1"),
      "6.6.2.3.3-5");
  BREAKS(with(schemas(structure(element("pdfaSchema:valueType", "b"))), "1"),
      "6.6.2.3.3-6");
  BREAKS(with(schemas(structure(element("pdfaSchema:other", "b"))), "1"),
      "6.6.2.3.2-1");

  const auto type = [](const string & fields) {
    return structure(element("pdfaType:type", "Pair") +
        element("pdfaType:namespaceURI", "urn:t/") +
        element("pdfaType:prefix", "t") +
        element("pdfaType:description", "d") +
        element("pdfaType:field", fields));
  };
  const auto field = [](const string & kind) {
    return structure(element("pdfaField:name", "a") +
        element("pdfaField:valueType", kind) +
        element("pdfaField:description", "d"));
  };
  const auto pair = [](const string & value) {
    return "<rdf:Description xmlns:t=\"urn:t/\">" +
        element("t:a", value) + "</rdf:Description>";
  };
  const string custom = schemas(
      schema(property_as("pair"), type(array("Seq", field("Integer")))));
  EXPECT_EQ(about_metadata(with(custom, pair("1"))), std::set<string>());
  BREAKS(with(custom, pair("x")), "6.6.2.3.1-2");
  BREAKS(with(custom, "1"), "6.6.2.3.1-2");
  KEEPS(with(schemas(schema(property_as("Pair"),
                 type(array("Seq", field("Integer") + field("Text"))))),
            pair("x")),
      "6.6.2.3.1-2");
  BREAKS(with(schemas(schema(property_as("Pair"),
                  type(array("Bag", field("Integer"))))),
             pair("1")),
      "6.6.2.3.3-15");
  const string fieldless = schemas(
      schema(property_as("Pair"), type(array("Seq", item("a")))));
  for (int test = 16; test <= 18; test++) {
    BREAKS(with(fieldless, "1"), "6.6.2.3.3-" + std::to_string(test));
  }
}

TEST(Pdfa, EveryMetadataStreamIsChecked) {
  const string meta = "/Type /Metadata /Subtype /XML";
  const string main = packet(schemas(schema(property_as("Integer"))));
  const auto two = [&](const string & other) {
    return page_of("", "",
        {stream(meta, main), stream(meta, other)}, "/Metadata 6 0 R",
        "/Metadata 5 0 R");
  };
  KEEPS(two(packet(uses("1"))), "6.6.2.3.1-1");
  BREAKS(two(packet(uses("a"))), "6.6.2.3.1-2");
  BREAKS(two(packet(of("urn:y/", "<p:n/>"))), "6.6.2.3.1-1");
  BREAKS(two("junk<"), "6.6.2.1-4");
  /* A stream that does not say it is metadata is not read. */
  KEEPS(page_of("", "", {stream(meta, main), stream("", "junk<")},
            "/Metadata 6 0 R", "/Metadata 5 0 R"),
      "6.6.2.1-4");
}

TEST(Pdfa, RunningOutOfMemoryIsSaid) {
  const string meta = "/Type /Metadata /Subtype /XML";
  const string xmp = packet(schemas(schema(property_as("seq Integer"))) +
      uses(array("Seq", item("1"))));
  const string bytes = page_of("", "",
      {stream(meta, xmp), stream(meta, xmp)}, "/Metadata 6 0 R",
      "/Metadata 5 0 R");
  bool finished = false;
  for (size_t i = 0; !finished; i++) {
    Failing failing;
    {
      Loaded l(bytes, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = i;
      GPDF_CheckReport * report = nullptr;
      const GPDF_Result result =
          gpdf_check(l.doc, GPDF_CHECK_PDFA_2B, &report);
      finished = !failing.failed;
      EXPECT_EQ(result, finished ? GPDF_OK : GPDF_ERR_OOM) << i;
      gpdf_check_report_destroy(report);
      failing.left = SIZE_MAX;
    }
    ASSERT_EQ(failing.live, 0u) << i;
  }
}

TEST(Pdfa, TheIdentification) {
  const auto with = [](const string & properties,
                        const string & prefix = "pdfaid") {
    const string xmp =
        "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf="
        "\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
        "<rdf:Description rdf:about=\"\" xmlns:" +
        prefix + "=\"http://www.aiim.org/pdfa/ns/id/\" " + properties +
        "/></rdf:RDF></x:xmpmeta>";
    return page_of("", "",
        {stream("/Type /Metadata /Subtype /XML", xmp)}, "",
        "/Metadata 5 0 R");
  };
  const auto claim = [&](const string & part, const string & level) {
    return with("pdfaid:part=\"" + part + "\" pdfaid:conformance=\"" + level +
        "\"");
  };
  BREAKS(page_of("", ""), "6.6.2.1-1");
  KEEPS(claim("2", "B"), "6.6.2.1-1");
  BREAKS(with(""), "6.6.4-1");
  KEEPS(claim("2", "B"), "6.6.4-1");
  KEEPS(claim("2", "B"), "6.6.4-2");
  BREAKS(claim("1", "B"), "6.6.4-2");
  KEEPS(claim("2", "U"), "6.6.4-3");
  KEEPS(claim("2", "A"), "6.6.4-3");
  BREAKS(claim("2", "X"), "6.6.4-3");
  EXPECT_TRUE(has(broken(claim("2", "B"), GPDF_CHECK_PDFA_2U), "6.6.4-3"));
  EXPECT_FALSE(has(broken(claim("2", "U"), GPDF_CHECK_PDFA_2U), "6.6.4-3"));
  BREAKS(with("a:part=\"2\" a:conformance=\"B\"", "a"), "6.6.4-4");
  BREAKS(with("a:part=\"2\" a:conformance=\"B\"", "a"), "6.6.4-5");
  KEEPS(claim("2", "B"), "6.6.4-4");
  KEEPS(with("pdfaid:rev=\"2020\""), "6.6.4-1");
  BREAKS(with("pdfaid:rev=\"2020\""), "6.6.4-2");
  KEEPS(claim("02", "B"), "6.6.4-2");
}

TEST(Pdfa, TheEndAndTheNumbers) {
  const string good = page_of("", "");
  KEEPS(good, "6.1.3-3");
  KEEPS(good.substr(0, good.size() - 1), "6.1.3-3");
  KEEPS(good.substr(0, good.size() - 1) + "\r\n", "6.1.3-3");
  BREAKS(good + "\n", "6.1.3-3");
  BREAKS(good + "x", "6.1.3-3");
  BREAKS(good.substr(0, good.size() - 1) + "\r\nx", "6.1.3-3");
  const string huge = "4" + string(38, '0') + ".0";
  const string most = "3" + string(38, '0') + ".0";
  const string tiny = "0." + string(38, '0') + "1";
  const string least = "0." + string(37, '0') + "2";
  BREAKS(page_of(huge + " w", ""), "6.1.13-2");
  KEEPS(page_of(most + " -0.0 w", ""), "6.1.13-2");
  BREAKS(page_of("-" + tiny + " w", ""), "6.1.13-5");
  KEEPS(page_of(least + " 0.000 w", ""), "6.1.13-5");
  BREAKS(page_of("", "", {}, "/X " + huge), "6.1.13-2");
  BREAKS(page_of("", "", {}, "/X " + tiny), "6.1.13-5");
}

TEST(Pdfa, FiltersAndProfiles) {
  const auto filtered = [](const string & entries) {
    return page_of("", "", {stream(entries, "")}, "/X 5 0 R");
  };
  BREAKS(filtered("/Filter /LZWDecode"), "6.1.7.2-1");
  BREAKS(filtered("/Filter [/FlateDecode /Fl]"), "6.1.7.2-1");
  KEEPS(filtered("/Filter [/ASCII85Decode /FlateDecode]"), "6.1.7.2-1");
  KEEPS(filtered("/Filter /Crypt"), "6.1.7.2-1");
  KEEPS(filtered("/Filter /Crypt /DecodeParms <</Name /Identity>>"),
      "6.1.7.2-1");
  BREAKS(filtered("/Filter [/Crypt] /DecodeParms [<</Name /Mine>>]"),
      "6.1.7.2-1");
  const auto based = [](const string & kind, const string & space) {
    return page_of("/A cs", "/ColorSpace <</A [/ICCBased 5 0 R]>>",
        {profile(kind, space)});
  };
  KEEPS(based("spac", "Lab "), "6.2.4.2-1");
  BREAKS(based("link", "RGB "), "6.2.4.2-1");
  BREAKS(based("mntr", "HSV "), "6.2.4.2-1");
  BREAKS(page_of("", "", {profile("mntr", "RGB ")}, "",
             "/OutputIntents [<</S /GTS_PDFX /DestOutputProfileRef <<>>>>]"),
      "6.2.3-3");
  /* Parts 2 and 3 forbid it in a PDF/X intent only, part 4 in every one. */
  const string archival = page_of("", "", {profile("mntr", "RGB ")}, "",
      "/OutputIntents [<</S /GTS_PDFA1 /DestOutputProfileRef <<>>>>]");
  KEEPS(archival, "6.2.3-3");
  EXPECT_TRUE(has(broken(archival, GPDF_CHECK_PDFA_4), "6.2.3-3"));
  string names = "[/DeviceN [";
  for (int i = 0; i < 33; i++) {
    names += "/None ";
  }
  BREAKS(page_of("/A cs",
             "/ColorSpace <</A " + names + "] /DeviceGray null]>>"),
      "6.1.13-9");
}

TEST(Pdfa, FontDictionaries) {
  const auto with = [](const string & font, std::vector<string> more = {}) {
    std::vector<string> objects = {"<<" + font + ">>"};
    objects.insert(objects.end(), more.begin(), more.end());
    return page_of(SHOWN, "/Font <</F 5 0 R>>", objects);
  };
  const string whole = "/Type /Font /Subtype /Type1 /BaseFont /A /FirstChar 1 "
                       "/LastChar 2 /Widths [5 5]";
  for (int test = 1; test <= 7; test++) {
    KEEPS(with(whole), "6.2.11.2-" + std::to_string(test));
  }
  BREAKS(with("/Subtype /Type1 /BaseFont /A"), "6.2.11.2-1");
  BREAKS(with("/Type /Font /Subtype /Type2 /BaseFont /A"), "6.2.11.2-2");
  BREAKS(with("/Type /Font /Subtype /Type1"), "6.2.11.2-3");
  BREAKS(with("/Type /Font /Subtype /Type1 /BaseFont /A"), "6.2.11.2-4");
  BREAKS(with("/Type /Font /Subtype /Type1 /BaseFont /A"), "6.2.11.2-5");
  BREAKS(with("/Type /Font /Subtype /Type1 /BaseFont /A /FirstChar 1 "
              "/LastChar 3 /Widths [5 5]"),
      "6.2.11.2-6");
  KEEPS(with("/Type /Font /Subtype /Type1 /BaseFont /Helvetica"),
      "6.2.11.2-4");
  BREAKS(with(whole + " /FontDescriptor <</FontFile3 6 0 R>>",
             {stream("/Subtype /Type1", "")}),
      "6.2.11.2-7");
  const auto composite = [&](const string & info, const string & encoding,
                             const string & cmap = "") {
    return with("/Type /Font /Subtype /Type0 /BaseFont /A /DescendantFonts "
                "[<</Type /Font /Subtype /CIDFontType0 /BaseFont /A "
                "/CIDSystemInfo <<" +
            info + ">>>>] /Encoding " + encoding,
        {stream("/Type /CMap /CIDSystemInfo <<" + cmap + ">>", "")});
  };
  const string japan = "/Registry (Adobe) /Ordering (Japan1) /Supplement 2";
  KEEPS(composite(japan, "/90ms-RKSJ-H"), "6.2.11.3.1-1");
  KEEPS(composite(japan, "/V"), "6.2.11.3.1-1");
  BREAKS(composite(japan, "/GBK-EUC-H"), "6.2.11.3.1-1");
  KEEPS(composite(japan, "/Identity-H"), "6.2.11.3.1-1");
  BREAKS(composite(japan, "/Nobody-H"), "6.2.11.3.1-1");
  KEEPS(composite(japan, "6 0 R", japan), "6.2.11.3.1-1");
  BREAKS(composite(japan, "6 0 R",
             "/Registry (Adobe) /Ordering (GB1) /Supplement 2"),
      "6.2.11.3.1-1");
  BREAKS(composite(japan, "6 0 R",
             "/Registry (Adobe) /Ordering (Japan1) /Supplement 1"),
      "6.2.11.3.1-1");
}

TEST(Pdfa, WhatTheCatalogMayNotHave) {
  const auto with = [](const string & catalog, const string & page = "") {
    return page_of("", "", {"<</Type /OCG /Name (a)>>"}, page, catalog);
  };
  BREAKS(with("/Requirements []"), "6.11-1");
  BREAKS(with("/Names <</AlternatePresentations <<>>>>"), "6.10-1");
  BREAKS(with("", "/PresSteps <<>>"), "6.10-2");
  const auto layers = [&](const string & d, const string & others = "") {
    return with("/OCProperties <</OCGs [5 0 R] /D <<" + d + ">> " + others +
        ">>");
  };
  for (int test = 1; test <= 4; test++) {
    KEEPS(layers("/Name (d) /Order [[5 0 R]]", "/Configs [<</Name (e)>>]"),
        "6.9-" + std::to_string(test));
  }
  BREAKS(layers(""), "6.9-1");
  BREAKS(layers("/Name (d)", "/Configs [<</Name (d)>>]"), "6.9-2");
  BREAKS(layers("/Name (d) /Order []"), "6.9-3");
  BREAKS(layers("/Name (d) /AS []"), "6.9-4");
  const string note = "/Subtype /Square /Rect [0 0 5 5] /F 4 /AP <</N ";
  BREAKS(page_of("", "",
             {"<<" + note + "<</On 6 0 R>>>>>>",
                 stream("/Subtype /Form /BBox [0 0 1 1]", "")},
             "/Annots [5 0 R]"),
      "6.3.3-4");
}

TEST(Pdfa, EmbeddedFiles) {
  const auto with = [](const string & keys, const string & data) {
    return page_of("", "",
        {"<</Type /Filespec " + keys + " /EF <</F 6 0 R>>>>",
            stream("/Type /EmbeddedFile", data)},
        "/X 5 0 R");
  };
  const auto claiming = [](const string & part) {
    return page_of("", "",
        {stream("/Type /Metadata /Subtype /XML",
            "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf="
            "\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
            "<rdf:Description rdf:about=\"\" xmlns:pdfaid="
            "\"http://www.aiim.org/pdfa/ns/id/\" pdfaid:part=\"" +
                part + "\"/></rdf:RDF></x:xmpmeta>")},
        "", "/Metadata 5 0 R");
  };
  const string both = "/F (a) /UF (a)";
  /* A document of part 1 that meets its claim, checked like any other. */
  const string part_1 = with_binary(page_of("", "",
      {stream("/Type /Metadata /Subtype /XML",
          "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
          "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf="
          "\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
          "<rdf:Description rdf:about=\"\" xmlns:pdfaid="
          "\"http://www.aiim.org/pdfa/ns/id/\" pdfaid:part=\"1\" "
          "pdfaid:conformance=\"B\"/></rdf:RDF></x:xmpmeta>"
          "<?xpacket end=\"w\"?>")},
      "", "/Metadata 5 0 R"));
  EXPECT_EQ(broken(part_1, GPDF_CHECK_PDFA_1B), std::set<string>());
  KEEPS(with(both, part_1), "6.8-5");
  BREAKS(with(both, claiming("1")), "6.8-5");
  EXPECT_FALSE(has(broken(with(both, claiming("1")), GPDF_CHECK_PDFA_3B),
      "6.8-5"));
  EXPECT_TRUE(has(broken(with(both, claiming("1")), GPDF_CHECK_PDFA_4),
      "6.9-3"));
  EXPECT_FALSE(has(broken(with(both, part_1), GPDF_CHECK_PDFA_4), "6.9-3"));
  BREAKS(with("/F (a)", claiming("1")), "6.8-2");
  BREAKS(with("/UF (a)", claiming("1")), "6.8-2");
  KEEPS(with(both, claiming("1")), "6.8-2");
  BREAKS(with(both, claiming("3")), "6.8-5");
  BREAKS(with(both, "not a document"), "6.8-5");
  /* A claim of part 2 is checked, and this one is not met. */
  BREAKS(with(both, claiming("2")), "6.8-5");
}

/** A metadata stream that identifies the document as that part and level;
 * an empty level is none, and `extra` is more attributes. */
string claimed(const string & part, const string & level,
    const string & extra = "") {
  return stream("/Type /Metadata /Subtype /XML",
      "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf="
      "\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
      "<rdf:Description rdf:about=\"\" xmlns:pdfaid="
      "\"http://www.aiim.org/pdfa/ns/id/\" pdfaid:part=\"" +
          part + "\"" +
          (level.empty() ? "" : " pdfaid:conformance=\"" + level + "\"") +
          " " + extra + "/></rdf:RDF></x:xmpmeta>");
}

TEST(Pdfa, TheLevelsHaveTheirOwnRules) {
  const auto listed = [](GPDF_CheckLevel level) {
    std::set<string> out;
    for (size_t i = 0; i < gpdf_check_rule_count(level); i++) {
      const GPDF_CheckRule * rule = gpdf_check_rule(level, i);
      out.insert(string(rule->clause) + "-" + std::to_string(rule->test));
    }
    EXPECT_EQ(gpdf_check_rule(level, gpdf_check_rule_count(level)), nullptr);
    return out;
  };
  EXPECT_TRUE(has(listed(GPDF_CHECK_PDFA_2B), "6.8-5"));
  EXPECT_FALSE(has(listed(GPDF_CHECK_PDFA_2B), "6.8-3"));
  EXPECT_FALSE(has(listed(GPDF_CHECK_PDFA_2B), "6.2.11.7.2-1"));
  EXPECT_TRUE(has(listed(GPDF_CHECK_PDFA_2U), "6.2.11.7.2-1"));
  EXPECT_FALSE(has(listed(GPDF_CHECK_PDFA_3B), "6.8-5"));
  EXPECT_TRUE(has(listed(GPDF_CHECK_PDFA_3B), "6.8-3"));
  EXPECT_FALSE(has(listed(GPDF_CHECK_PDFA_3B), "6.7.2.2-1"));
  EXPECT_FALSE(has(listed(GPDF_CHECK_PDFA_3U), "6.7.2.2-1"));
  EXPECT_TRUE(has(listed(GPDF_CHECK_PDFA_3A), "6.7.2.2-1"));
  /* Level A of part 2 asks level U's rules and the tagged document's. */
  for (const string & rule : listed(GPDF_CHECK_PDFA_2U)) {
    EXPECT_TRUE(has(listed(GPDF_CHECK_PDFA_2A), rule)) << rule;
  }
  EXPECT_TRUE(has(listed(GPDF_CHECK_PDFA_2A), "6.7.3.3-1"));
  EXPECT_TRUE(has(listed(GPDF_CHECK_PDFA_2A), "6.8-5"));
  EXPECT_FALSE(has(listed(GPDF_CHECK_PDFA_2A), "6.8-3"));
  const auto level = [](const string & part, const string & claim,
                         GPDF_CheckLevel at) {
    return has(broken(page_of("", "", {claimed(part, claim)}, "",
                          "/Metadata 5 0 R"),
                   at),
        "6.6.4-3");
  };
  EXPECT_FALSE(level("2", "A", GPDF_CHECK_PDFA_2A));
  EXPECT_TRUE(level("2", "U", GPDF_CHECK_PDFA_2A));
}

TEST(Pdfa, TheIdentificationOfPdfa3) {
  const auto claim = [](const string & part, const string & level) {
    return page_of("", "", {claimed(part, level)}, "", "/Metadata 5 0 R");
  };
  const auto at = [](const string & document, GPDF_CheckLevel level) {
    return has(broken(document, level), "6.6.4-3");
  };
  EXPECT_FALSE(has(broken(claim("3", "B"), GPDF_CHECK_PDFA_3B), "6.6.4-2"));
  EXPECT_TRUE(has(broken(claim("2", "B"), GPDF_CHECK_PDFA_3B), "6.6.4-2"));
  EXPECT_FALSE(at(claim("3", "B"), GPDF_CHECK_PDFA_3B));
  EXPECT_FALSE(at(claim("3", "A"), GPDF_CHECK_PDFA_3B));
  EXPECT_TRUE(at(claim("3", "B"), GPDF_CHECK_PDFA_3U));
  EXPECT_FALSE(at(claim("3", "U"), GPDF_CHECK_PDFA_3U));
  EXPECT_TRUE(at(claim("3", "U"), GPDF_CHECK_PDFA_3A));
  EXPECT_FALSE(at(claim("3", "A"), GPDF_CHECK_PDFA_3A));
}

/** A document with a file specification, object 5, and its file, 6. */
string attached(const string & specification, const string & catalog,
    const string & file = "/Type /EmbeddedFile /Subtype /text#2Fplain",
    const std::vector<string> & more = {}, const string & page = "") {
  std::vector<string> objects = {
      "<<" + specification + ">>", stream(file, "hello")};
  objects.insert(objects.end(), more.begin(), more.end());
  return page_of("", "", objects, page, catalog);
}

TEST(Pdfa, AssociatedFiles) {
  const string named =
      "/Type /Filespec /F (a) /UF (a) /EF <</F 6 0 R>> ";
  const string related = named + "/AFRelationship /Data";
  const auto of = [](const string & document) {
    return broken(document, GPDF_CHECK_PDFA_3B);
  };
  EXPECT_FALSE(has(of(attached(related, "/AF [5 0 R]")), "6.8-3"));
  EXPECT_FALSE(has(of(attached(related, "/AF [5 0 R]")), "6.8-4"));
  EXPECT_FALSE(has(of(attached(related, "/AF [5 0 R]")), "6.8-1"));
  EXPECT_TRUE(has(of(attached(named, "/AF [5 0 R]")), "6.8-3"));
  EXPECT_TRUE(has(
      of(attached(named + "/AFRelationship (Data)", "/AF [5 0 R]")), "6.8-3"));
  EXPECT_TRUE(has(of(attached(related, "/X 5 0 R")), "6.8-4"));
  /* An AF entry that is not an array names nothing. */
  EXPECT_TRUE(has(of(attached(related, "/AF 5 0 R")), "6.8-4"));
  /* The page's, an annotation's, an element's and a marked-content one. */
  EXPECT_FALSE(has(of(attached(related, "", "/Subtype /a#2Fb", {},
                       "/AF [5 0 R]")),
      "6.8-4"));
  EXPECT_FALSE(has(of(attached(related, "/X 5 0 R", "/Subtype /a#2Fb",
                       {"<</Type /Annot /Subtype /Link /F 4 /Rect [0 0 0 0] "
                        "/AF [5 0 R]>>"},
                       "/Annots [7 0 R]")),
      "6.8-4"));
  EXPECT_FALSE(has(of(attached(related, "/X 5 0 R /StructTreeRoot 7 0 R",
                       "/Subtype /a#2Fb",
                       {"<</Type /StructTreeRoot /K 8 0 R>>",
                           "<</Type /StructElem /S /P /P 7 0 R "
                           "/AF [5 0 R]>>"})),
      "6.8-4"));
  EXPECT_FALSE(has(of(page_of("/AF /M BDC EMC", "/Properties <</M 7 0 R>>",
                       {"<<" + related + ">>",
                           stream("/Subtype /a#2Fb", "x"), "[5 0 R]"},
                       "", "/X 5 0 R")),
      "6.8-4"));
  /* A form's, though nothing paints it. */
  EXPECT_FALSE(has(of(page_of("", "/XObject <</F 7 0 R>>",
                       {"<<" + related + ">>",
                           stream("/Subtype /a#2Fb", "x"),
                           stream("/Subtype /Form /BBox [0 0 1 1] "
                                  "/AF [5 0 R]", "")},
                       "", "/X 5 0 R")),
      "6.8-4"));
  /* One that says it is a specification is one without a file, too. */
  EXPECT_TRUE(has(of(attached("/Type /Filespec /F (a)", "")), "6.8-3"));
  EXPECT_TRUE(has(of(attached("/Type /Filespec /F (a)", "")), "6.8-4"));
  /* The name tree's need not say so. */
  EXPECT_TRUE(has(of(attached("/F (a)",
                      "/Names <</EmbeddedFiles <</Names [(a) 5 0 R]>>>>")),
      "6.8-3"));
  /* One written inside another object cannot be named. */
  EXPECT_TRUE(has(of(page_of("", "", {}, "",
                      "/AF [<</Type /Filespec /F (a) "
                      "/AFRelationship /Data>>]")),
      "6.8-4"));
  EXPECT_FALSE(has(
      broken(attached(named, "/X 5 0 R"), GPDF_CHECK_PDFA_2B), "6.8-3"));
}

TEST(Pdfa, EmbeddedFilesStateTheirType) {
  const string specification = "/Type /Filespec /F (a) /UF (a) "
      "/AFRelationship /Data /EF <</F 6 0 R>>";
  const auto typed = [&](const string & subtype) {
    return has(broken(attached(specification, "/AF [5 0 R]",
                          "/Type /EmbeddedFile " + subtype),
                   GPDF_CHECK_PDFA_3B),
        "6.8-1");
  };
  EXPECT_TRUE(typed(""));
  EXPECT_TRUE(typed("/Subtype (text/plain)"));
  EXPECT_TRUE(typed("/Subtype /text"));
  EXPECT_TRUE(typed("/Subtype /text#2F"));
  EXPECT_TRUE(typed("/Subtype /#2Fplain"));
  EXPECT_TRUE(typed("/Subtype /a#2Fb#2Fc"));
  EXPECT_TRUE(typed("/Subtype /a!#2Fb"));
  EXPECT_FALSE(typed("/Subtype /x-a_b#2Fvnd.c+xml"));
}

/** A tagged document for level A: the structure tree root is object 5 and
 * holds one element, object 6, of type `type`. */
string tagged(const string & type, const string & role_map,
    const string & element = "", const string & catalog = "",
    const string & content = "") {
  return page_of(content, "",
      {"<</Type /StructTreeRoot /K 6 0 R /RoleMap <<" + role_map + ">>>>",
          "<</Type /StructElem /S /" + type + " /P 5 0 R " + element + ">>"},
      "", "/MarkInfo <</Marked true>> /StructTreeRoot 5 0 R " + catalog);
}

TEST(Pdfa, NamesAreUtf8) {
  const string tint = "<</FunctionType 2 /Domain [0 1] /N 1>>";
  const string bad = "<</Type /Font /Subtype /Type1 /BaseFont /#ff>>";
  const auto held = [](const string & resources) {
    return page_of("", resources);
  };
  const string rule = "6.1.8-1";
  /* What the resources hold answers, painted with or not. */
  BREAKS(held("/Font <</F " + bad + ">>"), rule);
  BREAKS(held("/ColorSpace <</C [/Separation /#ff /DeviceGray " + tint +
             "]>>"),
      rule);
  BREAKS(held("/ColorSpace <</C [/DeviceN [/#ff] /DeviceGray " + tint +
             "]>>"),
      rule);
  /* A composite font answers by its descendant's name and not its own. */
  const auto composite = [&](const string & outer, const string & inner) {
    return held("/Font <</F <</Type /Font /Subtype /Type0 /BaseFont /" +
        outer +
        " /Encoding /Identity-H /DescendantFonts [<</Type /Font /Subtype "
        "/CIDFontType2 /BaseFont /" +
        inner + ">>]>>>>");
  };
  BREAKS(composite("A", "#ff"), rule);
  KEEPS(composite("#ff", "A"), rule);
  /* The keys of the resource dictionaries are not read as text. */
  KEEPS(held("/ExtGState <</#ff <</LW 1>>>>"), rule);
  /* The structure tree answers at every level. */
  KEEPS(tagged("P", ""), rule);
  BREAKS(tagged("#ff", ""), rule);
  BREAKS(tagged("P", "/#ff /P"), rule);
  BREAKS(tagged("P", "/Y /#ff"), rule);
  EXPECT_FALSE(has(broken(tagged("#ff", ""), GPDF_CHECK_PDFA_1B), rule));
}

TEST(Pdfa, LevelAWantsATaggedDocument) {
  const auto of = [](const string & document) {
    return broken(document, GPDF_CHECK_PDFA_3A);
  };
  const string good = tagged("P", "");
  EXPECT_FALSE(has(of(good), "6.7.2.2-1"));
  EXPECT_FALSE(has(of(good), "6.7.3.3-1"));
  EXPECT_TRUE(has(of(page_of("", "")), "6.7.2.2-1"));
  EXPECT_TRUE(has(of(page_of("", "")), "6.7.3.3-1"));
  EXPECT_TRUE(has(of(page_of("", "", {}, "",
                      "/MarkInfo <</Marked false>>")),
      "6.7.2.2-1"));
  EXPECT_FALSE(has(broken(page_of("", ""), GPDF_CHECK_PDFA_3B), "6.7.3.3-1"));
}

TEST(Pdfa, LevelAWantsStandardTypes) {
  const auto rules = [](const string & type, const string & map) {
    std::set<string> out;
    for (const string & rule : broken(tagged(type, map), GPDF_CHECK_PDFA_3A)) {
      if (rule.rfind("6.7.3.4", 0) == 0) {
        out.insert(rule.substr(8));
      }
    }
    return out;
  };
  typedef std::set<string> S;
  EXPECT_EQ(rules("P", ""), S{});
  EXPECT_EQ(rules("Foo", ""), S{"1"});
  EXPECT_EQ(rules("Foo", "/Foo /Bar"), S{"1"});
  EXPECT_EQ(rules("Foo", "/Foo /Bar /Bar /P"), S{});
  EXPECT_EQ(rules("Foo", "/Foo /Bar /Bar /Foo"), S{"2"});
  EXPECT_EQ(rules("Foo", "/Foo /Foo"), S{"2"});
  /* The map is followed no further than a standard type. */
  EXPECT_EQ(rules("Foo", "/Foo /P /P /Foo"), S{});
  EXPECT_EQ(rules("P", "/P /H1 /H1 /P"), S{});
  EXPECT_EQ(rules("P", "/P /H1 /H1 /Foo"), S{});
  EXPECT_EQ(rules("P", "/P /Foo /Foo /P"), (S{"2", "3"}));
  EXPECT_EQ(rules("P", "/P /P"), S{});
  EXPECT_EQ(rules("P", "/P /H1"), S{});
  EXPECT_EQ(rules("P", "/P /Foo"), S{"3"});
  EXPECT_EQ(rules("P", "/P /Foo /Foo /H1"), S{});
  EXPECT_EQ(rules("P", "/P /Foo /Foo /P"), (S{"2", "3"}));
}

TEST(Pdfa, LevelAWantsLanguageTags) {
  const auto bad = [](const string & document) {
    return has(broken(document, GPDF_CHECK_PDFA_3A), "6.7.4-1");
  };
  const auto catalog = [&](const string & lang) {
    return bad(tagged("P", "", "", "/Lang " + lang));
  };
  EXPECT_FALSE(catalog("(en-US)"));
  EXPECT_FALSE(catalog("()"));
  EXPECT_FALSE(catalog("(de-1996)"));
  EXPECT_TRUE(catalog("(en_US)"));
  EXPECT_TRUE(catalog("(123)"));
  EXPECT_TRUE(bad(tagged("P", "", "/Lang (en_US)")));
  EXPECT_TRUE(bad(tagged("P", "", "", "", "/P <</Lang (en_US)>> BDC EMC")));
  EXPECT_FALSE(bad(tagged("P", "", "", "", "/P <</Lang (en_US)>> DP")));
}

/** A part 4 identification: the year of the revision and, for levels e and f,
 * the letter. */
string fourth(const string & level = "", const string & rev = "2020") {
  return claimed("4", level, "pdfaid:rev=\"" + rev + "\"");
}

/** What a one-page document breaks at a level of part 4. */
std::set<string> at4(const string & content, const string & resources,
    std::vector<string> more = {}, const string & page = "",
    const string & catalog = "", GPDF_CheckLevel level = GPDF_CHECK_PDFA_4) {
  return broken(page_of(content, resources, more, page, catalog), level);
}

TEST(Pdfa4, TheRulesAreItsOwn) {
  for (GPDF_CheckLevel level : {GPDF_CHECK_PDFA_4, GPDF_CHECK_PDFA_4E,
           GPDF_CHECK_PDFA_4F}) {
    EXPECT_GT(gpdf_check_rule_count(level), 90u);
  }
  Loaded l(page_of("", ""));
  GPDF_CheckReport * report = nullptr;
  ASSERT_EQ(gpdf_check(l.doc, GPDF_CHECK_PDFA_4, &report), GPDF_OK);
  EXPECT_EQ(gpdf_check_report_add(
                report, "6.2.10.9", 1, GPDF_Ref{1, 0}, 0),
      GPDF_OK);
  EXPECT_EQ(gpdf_check_report_add(
                report, "6.2.11.8", 1, GPDF_Ref{1, 0}, 0),
      GPDF_ERR_INVALID);
  gpdf_check_report_destroy(report);
}

TEST(Pdfa4, TheHeaderTheTrailerAndTheCatalog) {
  const string good = page_of("", "");
  EXPECT_TRUE(has(broken(good, GPDF_CHECK_PDFA_4), "6.1.2-1"));
  string two = good;
  two.replace(two.find("%PDF-1."), 8, "%PDF-2.0");
  EXPECT_FALSE(has(broken(two, GPDF_CHECK_PDFA_4), "6.1.2-1"));
  const auto info = [](const string & dictionary, const string & catalog) {
    return broken(file({"<</Type /Catalog /Pages 2 0 R " + catalog + ">>",
                           PAGES, PAGE, dictionary},
                      " /ID [<01> <02>] /Info 4 0 R"),
        GPDF_CHECK_PDFA_4);
  };
  EXPECT_TRUE(has(info("<</ModDate (D:2020)>>", ""), "6.1.3-4"));
  EXPECT_FALSE(has(info("<</ModDate (D:2020)>>", "/PieceInfo <<>>"),
      "6.1.3-4"));
  EXPECT_FALSE(has(info("<</ModDate (D:2020)>>", ""), "6.1.3-5"));
  EXPECT_TRUE(has(info("<</Title (x)>>", ""), "6.1.3-5"));
  EXPECT_FALSE(has(at4("", "", {}, "", "/Version /2.1"), "6.1.12-1"));
  EXPECT_TRUE(has(at4("", "", {}, "", "/Version /1.7"), "6.1.12-1"));
  EXPECT_TRUE(has(at4("", "", {}, "", "/Version /2.00"), "6.1.12-1"));
}

TEST(Pdfa4, TheIdentification) {
  const auto of = [](const string & metadata, GPDF_CheckLevel level) {
    return at4("", "", {metadata}, "", "/Metadata 5 0 R", level);
  };
  for (const char * rule : {"6.7.3-2", "6.7.3-3", "6.7.3-5"}) {
    EXPECT_FALSE(has(of(fourth(), GPDF_CHECK_PDFA_4), rule)) << rule;
  }
  EXPECT_TRUE(has(of(claimed("2", ""), GPDF_CHECK_PDFA_4), "6.7.3-2"));
  EXPECT_TRUE(has(of(claimed("4", ""), GPDF_CHECK_PDFA_4), "6.7.3-5"));
  EXPECT_TRUE(has(of(fourth("", "2021"), GPDF_CHECK_PDFA_4), "6.7.3-5"));
  EXPECT_TRUE(has(of(fourth("E"), GPDF_CHECK_PDFA_4), "6.7.3-3"));
  EXPECT_FALSE(has(of(fourth("E"), GPDF_CHECK_PDFA_4E), "6.7.3-3"));
  EXPECT_TRUE(has(of(fourth("e"), GPDF_CHECK_PDFA_4E), "6.7.3-3"));
  EXPECT_TRUE(has(of(fourth(), GPDF_CHECK_PDFA_4F), "6.7.3-3"));
  EXPECT_FALSE(has(of(fourth("F"), GPDF_CHECK_PDFA_4F), "6.7.3-3"));
  /* What part 2 asks of a packet, under part 4's numbers. */
  EXPECT_TRUE(
      has(of(stream("/Type /Metadata /Subtype /XML", "<no"),
              GPDF_CHECK_PDFA_4),
          "6.7.2.1-4"));
}

TEST(Pdfa4, NamesAreDefinedByTheStreamsOwnResources) {
  const std::set<string> nowhere = at4("/G gs", "");
  EXPECT_TRUE(has(nowhere, "6.2.2-3"));
  EXPECT_FALSE(has(nowhere, "6.2.2-2"));
  const std::set<string> inherited = at4("/F1 Do", "/XObject <</F1 5 0 R>>",
      {stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1]", "/F1 Do")});
  EXPECT_TRUE(has(inherited, "6.2.2-2"));
  EXPECT_FALSE(has(inherited, "6.2.2-3"));
  /* A form with resources of its own that lack the name. */
  const std::set<string> around = at4("/F1 Do", "/XObject <</F1 5 0 R>>",
      {stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Resources <<>>",
          "/F1 Do")});
  EXPECT_TRUE(has(around, "6.2.2-2"));
  EXPECT_FALSE(has(around, "6.2.2-3"));
}

TEST(Pdfa4, APropertyListNamedIsDefined) {
  const string rule = "6.2.2-3";
  const auto of = [](const string & content, const string & resources) {
    return broken(page_of(content, resources), GPDF_CHECK_PDFA_4);
  };
  const string listed = "/Properties <</P <</MCID 0>>>>";
  EXPECT_TRUE(has(of("/Span /Nope BDC EMC", ""), rule));
  EXPECT_TRUE(has(of("/Span /Nope DP", listed), rule));
  EXPECT_FALSE(has(of("/Span /P BDC EMC", listed), rule));
  EXPECT_FALSE(has(of("/Span <</MCID 0>> BDC EMC", ""), rule));
}

TEST(Pdfa4, TheGraphicsState) {
  const auto state = [](const string & entries) {
    return at4("/G gs", "/ExtGState <</G <<" + entries + ">>>>");
  };
  EXPECT_TRUE(has(state("/HTO [0 0]"), "6.2.5-3"));
  EXPECT_FALSE(has(state("/HTP [0 0]"), "6.2.5-3"));
  EXPECT_TRUE(has(state("/BM /Foo"), "6.2.9-1"));
}

TEST(Pdfa4, APageHasItsOwnOutputIntentAndBlendingSpace) {
  const string content = "0 0 0 rg 0 0 1 1 re f";
  const string rgb = "/Group <</S /Transparency /CS [/CalRGB <</WhitePoint "
                     "[1 1 1]>>]>>";
  EXPECT_TRUE(has(at4(content, ""), "6.2.4.3-2"));
  EXPECT_FALSE(has(at4(content, "", {}, rgb), "6.2.4.3-2"));
  /* A group's device space names none to blend in. */
  EXPECT_TRUE(has(at4(content, "", {},
                      "/Group <</S /Transparency /CS /DeviceRGB>>"),
      "6.2.4.3-2"));
  /* A form's group blends in its own space only when isolated. */
  const auto form = [&content](const string & isolated) {
    return at4("/F1 Do", "/XObject <</F1 5 0 R>>",
        {stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1] /Group <</S "
                "/Transparency /CS [/CalRGB <</WhitePoint [1 1 1]>>] " +
                     isolated + ">>",
            content)});
  };
  EXPECT_FALSE(has(form("/I true"), "6.2.4.3-2"));
  EXPECT_TRUE(has(form(""), "6.2.4.3-2"));
  string profile(128, '\0');
  profile.replace(8, 1, "\x02");
  profile.replace(12, 4, "mntr");
  profile.replace(16, 4, "RGB ");
  profile.replace(36, 4, "acsp");
  const string intent = "/OutputIntents [<</Type /OutputIntent /S /GTS_PDFA1 "
                        "/DestOutputProfile 5 0 R>>]";
  EXPECT_FALSE(has(at4(content, "", {stream("/N 3", profile)}, intent),
      "6.2.4.3-2"));
}

TEST(Pdfa4, AProfileInForceIsNotRepeatedAsACmykSpace) {
  const auto profile = [](char id) {
    string p(128, '\0');
    p.replace(8, 1, "\x02");
    p.replace(12, 4, "prtr");
    p.replace(16, 4, "CMYK");
    p.replace(36, 4, "acsp");
    p[84] = id;
    return stream("/N 4", p);
  };
  const auto of = [&profile](char used, char intended) {
    return at4("/C cs 0 0 0 0 scn 0 0 1 1 re f",
        "/ColorSpace <</C [/ICCBased 5 0 R]>>",
        {profile(used), profile(intended)}, "",
        "/OutputIntents [<</Type /OutputIntent /S /GTS_PDFA1 "
        "/DestOutputProfile 6 0 R>>]");
  };
  EXPECT_TRUE(has(of(1, 1), "6.2.4.2-3"));
  EXPECT_TRUE(has(of(0, 1), "6.2.4.2-3"));
  EXPECT_FALSE(has(of(1, 2), "6.2.4.2-3"));
  /* What follows the size a profile states is not compared. */
  const auto sized = [](const string & after) {
    string p(128, '\0');
    p.replace(3, 1, "\x80");
    p.replace(8, 1, "\x02");
    p.replace(12, 4, "prtr");
    p.replace(16, 4, "CMYK");
    p.replace(36, 4, "acsp");
    return stream("/N 4", p + after);
  };
  EXPECT_TRUE(has(at4("/C cs 0 0 0 0 scn 0 0 1 1 re f",
                      "/ColorSpace <</C [/ICCBased 5 0 R]>>",
                      {sized("x"), sized("")}, "",
                      "/OutputIntents [<</Type /OutputIntent /S /GTS_PDFA1 "
                      "/DestOutputProfile 6 0 R>>]"),
      "6.2.4.2-3"));
}

TEST(Pdfa4, AnnotationsAndActions) {
  const auto annotation = [](const string & entries, GPDF_CheckLevel level) {
    return at4("", "", {"<</Type /Annot " + entries + ">>"},
        "/Annots [5 0 R]", "", level);
  };
  const string solid = " /Subtype /3D /F 4 /Rect [0 0 0 0]";
  EXPECT_TRUE(has(annotation(solid, GPDF_CHECK_PDFA_4), "6.3.1-1"));
  EXPECT_FALSE(has(annotation(solid, GPDF_CHECK_PDFA_4E), "6.3.1-1"));
  EXPECT_FALSE(has(annotation("/Subtype /FileAttachment /F 4 /Rect [0 0 0 0]",
                       GPDF_CHECK_PDFA_4F),
      "6.3.1-1"));
  EXPECT_FALSE(has(annotation("/Subtype /Projection /F 4 /Rect [0 0 9 9]",
                       GPDF_CHECK_PDFA_4),
      "6.3.3-1"));
  const string moves = "/Subtype /Widget /F 4 /Rect [0 0 0 0] /AA <</O <<>>>>";
  EXPECT_FALSE(has(annotation(moves, GPDF_CHECK_PDFA_4), "6.4.1-1"));
  EXPECT_FALSE(has(annotation(moves, GPDF_CHECK_PDFA_4), "6.6.3-1"));
  EXPECT_TRUE(has(at4("", "", {}, "/AA <</O <<>>>>"), "6.6.3-1"));
  EXPECT_FALSE(has(at4("", "", {}, "/AA <</E <<>>>>"), "6.6.3-1"));
  const auto act = [](const string & type, GPDF_CheckLevel level) {
    return has(at4("", "", {}, "", "/OpenAction <</S /" + type + ">>", level),
        "6.6.1-1");
  };
  EXPECT_FALSE(act("JavaScript", GPDF_CHECK_PDFA_4));
  EXPECT_TRUE(act("Launch", GPDF_CHECK_PDFA_4));
  EXPECT_TRUE(act("Nothing", GPDF_CHECK_PDFA_4));
  EXPECT_TRUE(act("GoTo3DView", GPDF_CHECK_PDFA_4));
  EXPECT_FALSE(act("GoTo3DView", GPDF_CHECK_PDFA_4E));
}

TEST(Pdfa4, ActualTextHasNoPrivateUse) {
  const auto of = [](const string & text) {
    return has(at4("/Span <</ActualText <" + text + ">>> BDC EMC", ""),
        "6.2.10.8-1");
  };
  EXPECT_TRUE(of("FEFFE000"));
  EXPECT_TRUE(of("FEFFDB80DC00"));
  EXPECT_TRUE(of("EFBBBFEE8080"));
  EXPECT_FALSE(of("FEFF0041"));
  EXPECT_FALSE(of("FEFFF900"));
  EXPECT_TRUE(has(at4("", "",
                      {"<</Type /StructTreeRoot /K 6 0 R>>",
                          "<</Type /StructElem /S /P /P 5 0 R /ActualText "
                          "<FEFFE000>>>"},
                      "", "/StructTreeRoot 5 0 R"),
      "6.2.10.8-1"));
}

TEST(Pdfa4, EmbeddedFiles) {
  const string named = "/Type /Filespec /F (a) /UF (a) /EF <</F 6 0 R>> ";
  const auto of = [](const string & specification, GPDF_CheckLevel level) {
    return broken(attached(specification, "/AF [5 0 R]"), level);
  };
  EXPECT_TRUE(has(of(named, GPDF_CHECK_PDFA_4), "6.9-4"));
  EXPECT_FALSE(has(of(named + "/AFRelationship /Data", GPDF_CHECK_PDFA_4),
      "6.9-4"));
  /* A specification with no file says nothing of how it is related. */
  EXPECT_FALSE(has(of("/Type /Filespec /F (a)", GPDF_CHECK_PDFA_4), "6.9-4"));
  EXPECT_TRUE(has(of(named, GPDF_CHECK_PDFA_4), "6.9-3"));
  EXPECT_FALSE(has(of(named, GPDF_CHECK_PDFA_4F), "6.9-3"));
  EXPECT_TRUE(has(of(named, GPDF_CHECK_PDFA_4F), "6.9-5"));
  EXPECT_FALSE(has(at4("", "", {}, "", "/Names <</EmbeddedFiles <<>>>>",
                       GPDF_CHECK_PDFA_4F),
      "6.9-5"));
  EXPECT_TRUE(has(at4("", "",
                      {"<</Subtype /3D /F 4 /Rect [0 0 0 0] /3DD 6 0 R>>",
                          stream("/Type /3D /Subtype /Foo", "x")},
                      "/Annots [5 0 R]", "", GPDF_CHECK_PDFA_4E),
      "6.1.6.1-3"));
}

/** A part 1 identification. */
string first(const string & level = "B", const string & extra = "") {
  return claimed("1", level, extra);
}

/** What a one-page document breaks at a level of part 1. */
std::set<string> at1(const string & content, const string & resources,
    std::vector<string> more = {}, const string & page = "",
    const string & catalog = "", GPDF_CheckLevel level = GPDF_CHECK_PDFA_1B) {
  return broken(page_of(content, resources, more, page, catalog), level);
}

/** The same with one annotation, which is object 5. */
std::set<string> noted(const string & annotation) {
  return at1("", "", {annotation}, "/Annots [5 0 R]");
}

#define AT1(set, rule) EXPECT_TRUE(has(set, rule)) << rule
#define NOT1(set, rule) EXPECT_FALSE(has(set, rule)) << rule

TEST(Pdfa1, TheRulesAreItsOwn) {
  const auto listed = [](GPDF_CheckLevel level) {
    std::set<string> out;
    for (size_t i = 0; i < gpdf_check_rule_count(level); i++) {
      const GPDF_CheckRule * rule = gpdf_check_rule(level, i);
      out.insert(string(rule->clause) + "-" + std::to_string(rule->test));
    }
    return out;
  };
  EXPECT_GT(listed(GPDF_CHECK_PDFA_1B).size(), 100u);
  AT1(listed(GPDF_CHECK_PDFA_1A), "6.8.2.2-1");
  AT1(listed(GPDF_CHECK_PDFA_1A), "6.3.8-1");
  NOT1(listed(GPDF_CHECK_PDFA_1B), "6.8.2.2-1");
  NOT1(listed(GPDF_CHECK_PDFA_1B), "6.3.8-1");
  NOT1(listed(GPDF_CHECK_PDFA_1B), "6.2.11.2-1");
  const auto claim = [](const string & metadata, GPDF_CheckLevel level) {
    return at1("", "", {metadata}, "", "/Metadata 5 0 R", level);
  };
  NOT1(claim(first(), GPDF_CHECK_PDFA_1B), "6.7.11-2");
  AT1(claim(claimed("2", "B"), GPDF_CHECK_PDFA_1B), "6.7.11-2");
  NOT1(claim(first("A"), GPDF_CHECK_PDFA_1B), "6.7.11-3");
  AT1(claim(first("U"), GPDF_CHECK_PDFA_1B), "6.7.11-3");
  AT1(claim(first("B"), GPDF_CHECK_PDFA_1A), "6.7.11-3");
}

/** What part 1 says of an object the catalog refers to. */
std::set<string> kept(const string & object) {
  return at1("", "", {object}, "", "/X 5 0 R");
}

TEST(Pdfa1, TheFileAndItsLimits) {
  const string good = page_of("", "");
  NOT1(broken(good, GPDF_CHECK_PDFA_1B), "6.1.2-1");
  NOT1(broken(good, GPDF_CHECK_PDFA_1B), "6.1.4-3");
  /* Offsets may be counted from a header that does not start the file. */
  NOT1(broken("junk\n" + good, GPDF_CHECK_PDFA_1B), "6.1.4-3");
  /* Only part 1 asks for one space in a subsection header. */
  string wide = "junk\n" + good;
  wide.replace(wide.rfind("xref\n0 "), 7, "xref\n0  ");
  AT1(broken(wide, GPDF_CHECK_PDFA_1B), "6.1.4-1");
  KEEPS(wide, "6.1.4-1");
  /* Part 1 asks for the ID entry, the later parts for strings in it. */
  const string blank = "/ID [<> <>]";
  string unnamed = good;
  unnamed.replace(unnamed.find("/ID [<01> <02>]"), blank.size() + 4,
      blank + "    ");
  NOT1(broken(unnamed, GPDF_CHECK_PDFA_1B), "6.1.3-1");
  BREAKS(unnamed, "6.1.3-1");
  string odd = good;
  odd.replace(0, 8, "%PDF-1.x");
  AT1(broken(odd, GPDF_CHECK_PDFA_1B), "6.1.2-1");
  odd.replace(0, 8, "%PDF-x.4");
  AT1(broken(odd, GPDF_CHECK_PDFA_1B), "6.1.2-1");
  /* The trailer's values are looked at too. */
  AT1(broken(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE},
                 " /ID [<01> <02>] /X 40000.0"),
          GPDF_CHECK_PDFA_1B),
      "6.1.12-2");
  AT1(at1("", "", {}, "", "/AA <<>>"), "6.6.2-3");
  AT1(at1("", "", {}, "", "/OCProperties <</OCGs [] /D <<>>>>"),
      "6.1.13-1");
  AT1(at1("", "", {}, "", "/Names <</EmbeddedFiles <<>>>>"), "6.1.11-2");
  AT1(kept("<</Type /Filespec /F (a) /EF <<>>>>"), "6.1.11-1");
  NOT1(kept("<</Type /Filespec /F (a)>>"), "6.1.11-1");
  AT1(kept("[40000.0]"), "6.1.12-2");
  NOT1(kept("[40000 32767.0]"), "6.1.12-2");
  AT1(at1("40000.0 0 m", ""), "6.1.12-2");
  NOT1(kept("(" + string(65535, 'a') + ")"), "6.1.12-3");
  AT1(kept("(" + string(65536, 'a') + ")"), "6.1.12-3");
  string numbers, entries;
  for (int i = 0; i < 8192; i++) {
    numbers += "0 ";
  }
  for (int i = 0; i < 4096; i++) {
    entries += "/K" + std::to_string(i) + " 0 ";
  }
  AT1(kept("[" + numbers + "]"), "6.1.12-5");
  AT1(at1("[" + numbers + "] TJ", ""), "6.1.12-5");
  AT1(kept("<<" + entries + ">>"), "6.1.12-6");
  NOT1(kept("<<" + entries + "/K0 null >>"), "6.1.12-1");
  AT1(kept(stream("/Filter /LZWDecode", "")), "6.1.10-1");
  NOT1(kept(stream("/Filter /Foo", "")), "6.1.10-1");
  AT1(at1("BI /W 1 /H 1 /CS /G /BPC 8 /F /LZW ID x EI", ""), "6.1.10-2");
  AT1(at1("", "",
          {stream("/Type /Metadata /Subtype /XML /Filter /Foo", "")}, "",
          "/Metadata 5 0 R"),
      "6.7.2-2");
}

TEST(Pdfa1, ASectionThatIsAStreamIsRefused) {
  const std::vector<string> objects = {
      "<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE, stream("", "")};
  string out = "%PDF-1.5\n";
  std::vector<size_t> offsets;
  for (size_t i = 0; i < objects.size(); i++) {
    offsets.push_back(out.size());
    out += std::to_string(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
  }
  const size_t at = out.size();
  offsets.push_back(at);
  string table(7, '\0');
  for (size_t offset : offsets) {
    table += '\x01';
    for (int shift = 24; shift >= 0; shift -= 8) {
      table += static_cast<char>(offset >> shift);
    }
    table += string(2, '\0');
  }
  out += "5 0 obj\n<</Type /XRef /Size 6 /W [1 4 2] /Root 1 0 R /Length " +
      std::to_string(table.size()) + ">>\nstream\n" + table +
      "\nendstream\nendobj\nstartxref\n" + std::to_string(at) +
      "\n%%EOF\n";
  AT1(broken(out, GPDF_CHECK_PDFA_1B), "6.1.4-3");
}

TEST(Pdfa1, ThereIsNoTransparency) {
  const auto state = [](const string & entries) {
    return at1("/G gs", "/ExtGState <</G <<" + entries + ">>>>");
  };
  AT1(state("/SMask /Foo"), "6.4-1");
  NOT1(state("/SMask /None"), "6.4-1");
  AT1(state("/BM /Multiply"), "6.4-4");
  AT1(state("/BM [/Normal]"), "6.4-4");
  NOT1(state("/BM /Compatible"), "6.4-4");
  AT1(state("/CA 0.999"), "6.4-5");
  NOT1(state("/CA 1.0000001"), "6.4-5");
  AT1(state("/ca 2"), "6.4-6");
  NOT1(state("/ca 0.9999999"), "6.4-6");
  AT1(state("/TR /Identity"), "6.2.8-1");
  const string group = "/Group <</S /Transparency /CS /DeviceGray>>";
  AT1(at1("", "", {}, group), "6.4-3");
  const auto form = [](const string & entries) {
    return at1("/F1 Do", "/XObject <</F1 5 0 R>>",
        {stream("/Type /XObject /Subtype /Form /BBox [0 0 1 1] " + entries,
            "")});
  };
  AT1(form(group), "6.4-3");
  AT1(form("/SMask /None"), "6.4-2");
  AT1(form("/OPI <<>>"), "6.2.4-2");
  AT1(form("/PS 5 0 R"), "6.2.5-1");
  AT1(form("/Subtype2 /PS"), "6.2.5-1");
}

TEST(Pdfa1, ImagesAndColor) {
  const auto image = [](const string & entries) {
    return at1("/I Do", "/XObject <</I 5 0 R>>",
        {stream("/Type /XObject /Subtype /Image /Width 1 /Height 1 " + entries,
            "xx")});
  };
  AT1(image("/SMask /None /ImageMask true"), "6.4-2");
  AT1(image("/ColorSpace /DeviceGray /BitsPerComponent 16"), "6.2.4-4");
  NOT1(image("/ColorSpace /DeviceGray /BitsPerComponent 8"), "6.2.4-4");
  const auto names = [](int count) {
    string out;
    for (int i = 0; i < count; i++) {
      out += "/C" + std::to_string(i) + " ";
    }
    return at1("/S cs", "/ColorSpace <</S [/DeviceN [" + out +
                   "] /DeviceGray 5 0 R]>>",
        {"<</FunctionType 2 /Domain [0 1] /N 1>>"});
  };
  AT1(names(9), "6.1.12-9");
  NOT1(names(8), "6.1.12-9");
  const auto profile = [](char version, const string & space, int n,
                           bool output) {
    string bytes(128, '\0');
    bytes[8] = version;
    bytes.replace(12, 4, "mntr");
    bytes.replace(16, 4, space);
    bytes.replace(36, 4, "acsp");
    const string object = stream("/N " + std::to_string(n), bytes);
    return output
        ? at1("", "", {object}, "",
              "/OutputIntents [<</Type /OutputIntent /S /GTS_PDFA1 "
              "/DestOutputProfile 5 0 R>>]")
        : at1("/S cs", "/ColorSpace <</S [/ICCBased 5 0 R]>>", {object});
  };
  NOT1(profile(2, "RGB ", 3, true), "6.2.2-1");
  AT1(profile(4, "RGB ", 3, true), "6.2.2-1");
  AT1(profile(2, "CMYK", 3, true), "6.2.3.2-2");
  NOT1(profile(2, "RGB ", 3, false), "6.2.3.2-1");
  AT1(profile(3, "RGB ", 3, false), "6.2.3.2-1");
  AT1(profile(2, "GRAY", 3, false), "6.2.3.2-2");
  NOT1(profile(2, "Lab ", 3, false), "6.2.3.2-2");
}

TEST(Pdfa1, Annotations) {
  const string good = "<</Subtype /Link /F 4 /Rect [0 0 0 0]>>";
  for (const char * rule : {"6.5.2-1", "6.5.3-1", "6.5.3-2", "6.5.3-3"}) {
    NOT1(noted(good), rule);
  }
  AT1(noted("<</Subtype /Polygon /F 4 /Rect [0 0 0 0]>>"), "6.5.2-1");
  AT1(noted("<</Subtype /Link /F 4 /CA 0.5 /Rect [0 0 0 0]>>"), "6.5.3-1");
  AT1(noted("<</Subtype /Popup /Rect [0 0 0 0]>>"), "6.5.3-2");
  AT1(noted("<</Subtype /Link /F 36 /Rect [0 0 0 0]>>"), "6.5.3-2");
  AT1(noted("<</Subtype /Link /F 4 /C [] /Rect [0 0 0 0]>>"), "6.5.3-3");
  /* An output intent that is not RGB does not allow a color either. */
  string cmyk(128, '\0');
  cmyk[8] = 2;
  cmyk.replace(12, 4, "prtr");
  cmyk.replace(16, 4, "CMYK");
  cmyk.replace(36, 4, "acsp");
  AT1(at1("", "",
          {"<</Subtype /Link /F 4 /C [] /Rect [0 0 0 0]>>",
              stream("/N 4", cmyk)},
          "/Annots [5 0 R]",
          "/OutputIntents [<</Type /OutputIntent /S /GTS_PDFA1 "
          "/DestOutputProfile 6 0 R>>]"),
      "6.5.3-3");
  const string widget = "<</Subtype /Widget /FT /Tx /F 4 /Rect [0 0 0 0] ";
  AT1(noted(widget + "/A <</S /GoTo>>>>"), "6.6.1-3");
  AT1(noted(widget + "/AA <<>>>>"), "6.6.2-1");
  AT1(noted(widget + "/AA <<>>>>"), "6.6.2-2");
  AT1(noted(widget + ">>"), "6.9-2");
  AT1(at1("", "", {"<</FT /Tx /AA <<>>>>"}, "",
          "/AcroForm <</Fields [5 0 R]>>"),
      "6.6.2-2");
}

TEST(Pdfa1, Fonts) {
  const auto font = [](const string & dictionary,
                        std::vector<string> more = {}) {
    more.insert(more.begin(), dictionary);
    return at1("BT /F 1 Tf (a) Tj ET", "/Font <</F 5 0 R>>", more);
  };
  const auto program = [&font](const string & subtype) {
    return font(
        "<</Type /Font /Subtype /Type1 /BaseFont /A /FontDescriptor 6 0 R>>",
        {"<</Type /FontDescriptor /FontFile3 7 0 R>>",
            stream("/Subtype /" + subtype, "x")});
  };
  AT1(program("OpenType"), "6.3.2-7");
  NOT1(program("Type1C"), "6.3.2-7");
  const string composite =
      "<</Type /Font /Subtype /Type0 /BaseFont /A /DescendantFonts [<</Type "
      "/Font /Subtype /CIDFontType0 /BaseFont /A /CIDSystemInfo <</Registry "
      "(Adobe) /Ordering (Japan1) /Supplement 9>>>>] /Encoding ";
  AT1(font(composite + "/90ms-RKSJ-H>>"), "6.3.3.3-1");
  NOT1(font(composite + "/Identity-H>>"), "6.3.3.3-1");
  const auto using_ = [&](const string & use) {
    return font(composite + "6 0 R>>",
        {stream("/Type /CMap /CMapName /A /CIDSystemInfo <</Registry (Adobe) "
                "/Ordering (Japan1) /Supplement 0>> /UseCMap " +
                    use,
            "")});
  };
  AT1(using_("/90ms-RKSJ-H"), "6.3.3.3-1");
  NOT1(using_("/Identity-H"), "6.3.3.3-1");
  /* One carried in the file is embedded, whatever its name. */
  NOT1(font(composite + "6 0 R>>",
           {stream("/Type /CMap /CMapName /A /CIDSystemInfo <</Registry "
                   "(Adobe) /Ordering (Japan1) /Supplement 0>> /UseCMap 7 0 R",
                ""),
               stream("/Type /CMap /CMapName /B", "")}),
      "6.3.3.3-1");
  /* The supplement may be the later one. */
  NOT1(using_("/Identity-H"), "6.3.3.1-1");
  /* The map of a TrueType CIDFont is asked where it is rendered; the later
   * parts ask it of text shown in any mode. */
  const auto hidden = [](const string & content, GPDF_CheckLevel level) {
    return broken(page_of(content, "/Font <</F 5 0 R>>",
                      {"<</Type /Font /Subtype /Type0 /DescendantFonts "
                       "[<</Subtype /CIDFontType2 /FontDescriptor "
                       "<</FontFile2 6 0 R>>>>] /Encoding /Identity-H>>",
                          stream("", "")}),
        level);
  };
  NOT1(hidden("BT /F 1 Tf 3 Tr (a) Tj ET", GPDF_CHECK_PDFA_1B), "6.3.3.2-1");
  AT1(hidden("BT /F 1 Tf 3 Tr (a) Tj 0 Tr (a) Tj ET", GPDF_CHECK_PDFA_1B),
      "6.3.3.2-1");
  AT1(hidden("BT /F 1 Tf 3 Tr (a) Tj ET", GPDF_CHECK_PDFA_2B),
      "6.2.11.3.2-1");
  NOT1(hidden("BT /F 1 Tf ET", GPDF_CHECK_PDFA_2B), "6.2.11.3.2-1");
}

/** What a document with an information dictionary and XMP breaks. */
std::set<string> informed(const string & info, const string & properties,
    GPDF_CheckLevel level = GPDF_CHECK_PDFA_1B) {
  const string metadata = stream("/Type /Metadata /Subtype /XML",
      "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf="
      "\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
      "<rdf:Description rdf:about=\"\" "
      "xmlns:dc=\"http://purl.org/dc/elements/1.1/\" "
      "xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" "
      "xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\" "
      "xmlns:photoshop=\"http://ns.adobe.com/photoshop/1.0/\" "
      "xmlns:exif=\"http://ns.adobe.com/exif/1.0/\" "
      "xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\">" +
          properties + "</rdf:Description></rdf:RDF></x:xmpmeta>");
  return broken(file({"<</Type /Catalog /Pages 2 0 R /Metadata 4 0 R>>", PAGES,
                         PAGE, metadata, "<<" + info + ">>"},
                    " /ID [<01> <02>] /Info 5 0 R"),
      level);
}

TEST(Pdfa1, TheInformationDictionaryAndTheXmpAgree) {
  const auto alt = [](const string & name, const string & text) {
    return "<dc:" + name + "><rdf:Alt><rdf:li xml:lang=\"x-default\">" + text +
        "</rdf:li></rdf:Alt></dc:" + name + ">";
  };
  NOT1(informed("/Title (T)", alt("title", "T")), "6.7.3-2");
  AT1(informed("/Title (T)", alt("title", "U")), "6.7.3-2");
  AT1(informed("/Title (T)", ""), "6.7.3-2");
  NOT1(informed("/Title null", ""), "6.7.3-2");
  NOT1(informed("", alt("title", "U")), "6.7.3-2");
  AT1(informed("/Title /T", alt("title", "T")), "6.7.3-2");
  AT1(informed("/Title (T)", "<dc:title>T</dc:title>"), "6.7.3-2");
  const auto authors = [](const string & items) {
    return "<dc:creator><rdf:Seq>" + items + "</rdf:Seq></dc:creator>";
  };
  NOT1(informed("/Author (A)", authors("<rdf:li>A</rdf:li>")), "6.7.3-3");
  AT1(informed("/Author (A)", authors("<rdf:li>A</rdf:li><rdf:li>B</rdf:li>")),
      "6.7.3-3");
  AT1(informed("/Subject (S)", ""), "6.7.3-4");
  AT1(informed("/Keywords (K)", ""), "6.7.3-5");
  AT1(informed("/Creator (C)", ""), "6.7.3-6");
  AT1(informed("/Producer (P)", ""), "6.7.3-7");
  NOT1(informed("/Producer (P)", "<pdf:Producer>P</pdf:Producer>"),
      "6.7.3-7");
  const auto made = [](const string & info, const string & xmp) {
    return informed("/CreationDate (" + info + ")",
        "<xmp:CreateDate>" + xmp + "</xmp:CreateDate>");
  };
  NOT1(made("D:20200102030405+01'00'", "2020-01-02T02:04:05Z"), "6.7.3-1");
  NOT1(made("D:20200102030405", "2020-01-02T03:04:05.000Z"), "6.7.3-1");
  NOT1(made("D:20200102030405+03'00'", "2020-01-02T03:04:05+03"), "6.7.3-1");
  NOT1(made("D:2020", "2020-01-01T00:00:00Z"), "6.7.3-1");
  NOT1(made("D:20200102", "2020-01-02"), "6.7.3-1");
  AT1(made("D:2020", "2020"), "6.7.3-1");
  AT1(made("20200102030405Z", "2020-01-02T03:04:05Z"), "6.7.3-1");
  AT1(made("D:20200102030405Z", "2020-01-02T03:04:05.5Z"), "6.7.3-1");
  AT1(made("D:20200102030405Z", "2020-01-02T03:04:06Z"), "6.7.3-1");
  AT1(informed("/ModDate (D:2020)", ""), "6.7.3-8");
}

TEST(Pdfa1, XmpIsThatOf2004) {
  const auto with = [](const string & properties) {
    return informed("", properties);
  };
  NOT1(with("<xmp:Nickname>n</xmp:Nickname>"), "6.7.9-2");
  AT1(with("<xmp:Label>n</xmp:Label>"), "6.7.9-2");
  AT1(with("<pdfaid:corr>n</pdfaid:corr>"), "6.7.9-2");
  NOT1(with("<photoshop:SupplementalCategories>a"
            "</photoshop:SupplementalCategories>"),
      "6.7.9-3");
  AT1(with("<photoshop:SupplementalCategories><rdf:Bag><rdf:li>a</rdf:li>"
           "</rdf:Bag></photoshop:SupplementalCategories>"),
      "6.7.9-3");
  NOT1(with("<exif:GPSMeasureMode>2</exif:GPSMeasureMode>"), "6.7.9-3");
  AT1(with("<exif:GPSMeasureMode>t</exif:GPSMeasureMode>"), "6.7.9-3");
  NOT1(with("<exif:MakerNote>t</exif:MakerNote>"), "6.7.9-3");
  AT1(with("<exif:MakerNote><rdf:Seq><rdf:li>a</rdf:li></rdf:Seq>"
           "</exif:MakerNote>"),
      "6.7.9-3");
  AT1(with("<exif:MakerNote><rdf:Bag><rdf:li>a</rdf:li></rdf:Bag>"
           "</exif:MakerNote>"),
      "6.7.9-3");
  NOT1(with("<exif:GPSLatitude>10,20,30N</exif:GPSLatitude>"), "6.7.9-3");
  NOT1(with("<exif:GPSLatitude>10,20.50E</exif:GPSLatitude>"), "6.7.9-3");
  AT1(with("<exif:GPSLatitude>10,20.5N</exif:GPSLatitude>"), "6.7.9-3");
  AT1(with("<exif:GPSLatitude>10,20.5xN</exif:GPSLatitude>"), "6.7.9-3");
}

TEST(Pdfa1, TheValueTypesAreThoseOf2004) {
  const auto of = [](const string & type, GPDF_CheckLevel level) {
    return informed("",
        "</rdf:Description><rdf:Description rdf:about=\"\" "
        "xmlns:e=\"http://www.aiim.org/pdfa/ns/extension/\" "
        "xmlns:s=\"http://www.aiim.org/pdfa/ns/schema#\" "
        "xmlns:p=\"http://www.aiim.org/pdfa/ns/property#\">"
        "<pdfaExtension:schemas xmlns:pdfaExtension="
        "\"http://www.aiim.org/pdfa/ns/extension/\"><rdf:Bag>"
        "<rdf:li rdf:parseType=\"Resource\" xmlns:pdfaSchema="
        "\"http://www.aiim.org/pdfa/ns/schema#\" xmlns:pdfaProperty="
        "\"http://www.aiim.org/pdfa/ns/property#\">"
        "<pdfaSchema:schema>S</pdfaSchema:schema>"
        "<pdfaSchema:namespaceURI>urn:x</pdfaSchema:namespaceURI>"
        "<pdfaSchema:prefix>x</pdfaSchema:prefix>"
        "<pdfaSchema:property><rdf:Seq><rdf:li rdf:parseType=\"Resource\">"
        "<pdfaProperty:name>p</pdfaProperty:name>"
        "<pdfaProperty:valueType>" +
            type +
            "</pdfaProperty:valueType>"
            "<pdfaProperty:category>internal</pdfaProperty:category>"
            "<pdfaProperty:description>d</pdfaProperty:description>"
            "</rdf:li></rdf:Seq></pdfaSchema:property></rdf:li></rdf:Bag>"
            "</pdfaExtension:schemas>",
        level);
  };
  for (const char * later : {"Colorant", "bag Font", "Timecode"}) {
    AT1(of(later, GPDF_CHECK_PDFA_1B), "6.7.8-9");
    NOT1(of(later, GPDF_CHECK_PDFA_2B), "6.6.2.3.3-8");
  }
  NOT1(of("Dimensions", GPDF_CHECK_PDFA_1B), "6.7.8-9");
  NOT1(of("Text", GPDF_CHECK_PDFA_1B), "6.7.8-9");
}

TEST(Pdfa1, LevelAHasTheTypesOfPdf14) {
  const auto of = [](const string & document) {
    return broken(document, GPDF_CHECK_PDFA_1A);
  };
  NOT1(of(tagged("P", "")), "6.8.3.4-1");
  AT1(of(tagged("Annot", "")), "6.8.3.4-1");
  NOT1(of(tagged("Annot", "/Annot /Span")), "6.8.3.4-1");
  /* A standard type's own mapping is not looked round. */
  NOT1(of(tagged("P", "/P /Foo /Foo /P")), "6.8.3.4-2");
  AT1(of(tagged("A", "/A /B /B /A")), "6.8.3.4-2");
  NOT1(of(tagged("P", "", "", "/Lang (en-GB)")), "6.8.4-1");
  AT1(of(tagged("P", "", "", "/Lang (de-1996)")), "6.8.4-1");
  AT1(of(page_of("", "")), "6.8.3.3-1");
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
