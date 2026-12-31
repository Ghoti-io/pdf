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

#include "../files.hpp"
#include <ghoti.io/pdf/pdfa.h>
#include <set>

using namespace files;

namespace {

/** A binary comment, which the file builder's header lacks. */
const string BINARY = "%\xE2\xE3\xCF\xD3\n";

/** The rules a file breaks, as "clause-test". */
std::set<string> broken(const string & bytes, GPDF_PdfaLevel level = GPDF_PDFA_2B) {
  Loaded l(bytes);
  std::set<string> out;
  GPDF_PdfaReport * report = nullptr;
  EXPECT_EQ(gpdf_pdfa_check(l.doc, level, &report), GPDF_OK);
  for (size_t i = 0; i < gpdf_pdfa_finding_count(report); i++) {
    GPDF_PdfaFinding f = {};
    EXPECT_EQ(gpdf_pdfa_finding(report, i, &f), GPDF_OK);
    out.insert(string(f.rule->clause) + "-" + std::to_string(f.rule->test));
  }
  gpdf_pdfa_report_destroy(report);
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

bool has(const std::set<string> & rules, const string & rule) {
  return rules.count(rule) != 0;
}

#define BREAKS(document, rule) EXPECT_TRUE(has(broken(document), rule)) << rule
#define KEEPS(document, rule) EXPECT_FALSE(has(broken(document), rule)) << rule

TEST(Pdfa, TheRulesAreListed) {
  const size_t count = gpdf_pdfa_rule_count();
  EXPECT_GT(count, 100u);
  EXPECT_EQ(gpdf_pdfa_rule(count), nullptr);
  std::set<string> names;
  for (size_t i = 0; i < count; i++) {
    const GPDF_PdfaRule * r = gpdf_pdfa_rule(i);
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
  GPDF_PdfaReport * report = nullptr;
  EXPECT_EQ(gpdf_pdfa_check(nullptr, GPDF_PDFA_2B, &report),
      GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_pdfa_check(l.doc, GPDF_PDFA_LEVEL_COUNT, &report),
      GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_pdfa_check(l.doc, GPDF_PDFA_2B, &report), GPDF_OK);
  GPDF_PdfaFinding f;
  EXPECT_EQ(gpdf_pdfa_finding(report, gpdf_pdfa_finding_count(report), &f),
      GPDF_ERR_INVALID);
  const size_t before = gpdf_pdfa_finding_count(report);
  const GPDF_Ref where = {7, 0};
  EXPECT_EQ(gpdf_pdfa_report_add(report, "6.2.11.8", 1, where, 0), GPDF_OK);
  EXPECT_EQ(gpdf_pdfa_report_add(report, "6.2.11.8", 1, where, 0), GPDF_OK);
  EXPECT_EQ(gpdf_pdfa_finding_count(report), before + 1);
  EXPECT_EQ(gpdf_pdfa_report_add(report, "6.2.11.8", 9, where, 0),
      GPDF_ERR_INVALID);
  for (uint32_t i = 0; i < 300; i++) {
    EXPECT_EQ(gpdf_pdfa_report_add(
                  report, "6.2.11.4.1", 1, GPDF_Ref{i + 1, 0}, 0),
        GPDF_OK);
  }
  EXPECT_EQ(gpdf_pdfa_finding_count(report), before + 101);
  gpdf_pdfa_report_destroy(report);
  gpdf_pdfa_report_destroy(nullptr);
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
  BREAKS(page_of("/G gs", ""), "6.2.2-2");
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
  BREAKS(with("/ImageMask true"), "6.2.8-4");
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
  BREAKS(page_of("/G gs", faded), "6.2.10-2");
  KEEPS(page_of("/G gs", faded, {},
            "/Group <</S /Transparency /CS /DeviceRGB>>"),
      "6.2.10-2");
  KEEPS(intent("/G gs", "mntr", "RGB ", faded), "6.2.10-2");
  KEEPS(page_of("", ""), "6.2.10-2");
}

TEST(Pdfa, Fonts) {
  const auto with = [](const string & font, std::vector<string> more = {}) {
    std::vector<string> objects = {"<<" + font + ">>"};
    objects.insert(objects.end(), more.begin(), more.end());
    return page_of("/F 1 Tf", "/Font <</F 5 0 R>>", objects);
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
  BREAKS(with(composite + "6 0 R",
             {stream("", "1 begincidrange <0000> <00ff> 65300 endcidrange")}),
      "6.1.13-10");
  KEEPS(with(composite + "6 0 R",
            {stream("", "1 begincidrange <0000> <00ff> 65280 endcidrange")}),
      "6.1.13-10");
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
  EXPECT_TRUE(has(broken(claim("2", "B"), GPDF_PDFA_2U), "6.6.4-3"));
  EXPECT_FALSE(has(broken(claim("2", "U"), GPDF_PDFA_2U), "6.6.4-3"));
  BREAKS(with("a:part=\"2\" a:conformance=\"B\"", "a"), "6.6.4-4");
  BREAKS(with("a:part=\"2\" a:conformance=\"B\"", "a"), "6.6.4-5");
  KEEPS(claim("2", "B"), "6.6.4-4");
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
