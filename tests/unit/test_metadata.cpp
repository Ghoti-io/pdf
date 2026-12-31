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
 * The information dictionary, the XMP and the viewer preferences.
 */

#include "../files.hpp"

using namespace files;

namespace {

string packet(const string & inner, const string & attributes = "") {
  return "<?xpacket begin=\"\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?>"
         "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">"
         "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
         "<rdf:Description rdf:about=\"\""
         " xmlns:dc=\"http://purl.org/dc/elements/1.1/\""
         " xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\""
         " xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\"" +
      attributes + ">" + inner +
      "</rdf:Description></rdf:RDF></x:xmpmeta><?xpacket end=\"w\"?>";
}

/** A document with the information dictionary and XMP given, each optional. */
string document(const string & info, const string & xmp) {
  std::vector<string> objects = {string("<</Type /Catalog /Pages 2 0 R") +
          (xmp.empty() ? "" : " /Metadata 4 0 R") + ">>",
      PAGES, PAGE,
      xmp.empty() ? "null" : stream("/Type /Metadata /Subtype /XML", xmp),
      info.empty() ? "null" : "<<" + info + ">>"};
  return file(objects, info.empty() ? "" : " /Info 5 0 R");
}

GPDF_Metadata info_of(Loaded & l) {
  GPDF_Metadata m = {};
  EXPECT_EQ(gpdf_doc_info(l.doc, &m), GPDF_OK);
  return m;
}

GPDF_Metadata xmp_of(Loaded & l) {
  GPDF_Metadata m = {};
  EXPECT_EQ(gpdf_doc_xmp(l.doc, &m), GPDF_OK);
  return m;
}

GPDF_MetadataComparison compared(Loaded & l) {
  GPDF_MetadataComparison c = {};
  EXPECT_EQ(gpdf_doc_metadata_compare(l.doc, &c), GPDF_OK);
  return c;
}

constexpr uint32_t bit(GPDF_InfoField f) {
  return 1u << f;
}

TEST(Metadata, ReadsTheInformationDictionary) {
  Loaded l(document(
      "/Title (A title) /Author <FEFF00DC006E> /Subject (S) /Keywords (a, b)"
      " /Creator (Maker) /Producer (Writer) /CreationDate (D:20260131134500+02'00')"
      " /ModDate (sometime) /Trapped /True /Unknown (x)",
      ""));
  const GPDF_Metadata m = info_of(l);
  EXPECT_EQ(text(m.values[GPDF_INFO_TITLE]), "A title");
  EXPECT_EQ(text(m.values[GPDF_INFO_AUTHOR]), "\xC3\x9Cn");
  EXPECT_EQ(text(m.values[GPDF_INFO_SUBJECT]), "S");
  EXPECT_EQ(text(m.values[GPDF_INFO_KEYWORDS]), "a, b");
  EXPECT_EQ(text(m.values[GPDF_INFO_CREATOR]), "Maker");
  EXPECT_EQ(text(m.values[GPDF_INFO_PRODUCER]), "Writer");
  EXPECT_EQ(text(m.values[GPDF_INFO_CREATED]), "2026-01-31T13:45:00+02:00");
  /* What is no date is given as written. */
  EXPECT_EQ(text(m.values[GPDF_INFO_MODIFIED]), "sometime");
  EXPECT_EQ(text(m.values[GPDF_INFO_TRAPPED]), "True");
}

TEST(Metadata, ReadsEveryFormOfADate) {
  const struct {
    const char * written;
    const char * read;
  } dates[] = {{"D:2026", "2026"}, {"D:202602", "2026-02"},
      {"D:20260228", "2026-02-28"}, {"D:2026022813", "2026-02-28T13:00"},
      {"D:202602281345", "2026-02-28T13:45"},
      {"20260228134501", "2026-02-28T13:45:01"},
      {"D:20260228134501Z", "2026-02-28T13:45:01Z"},
      {"D:20260228134501Z00'00'", "2026-02-28T13:45:01Z"},
      {"D:20260228134501-05'30", "2026-02-28T13:45:01-05:30"},
      {"D:20260228134501+0100", "2026-02-28T13:45:01+01:00"},
      /* Not dates, and so as written. */
      {"D:20260229", "D:20260229"}, {"D:20261301", "D:20261301"},
      {"D:2026022824", "D:2026022824"}, {"D:20260228+24", "D:20260228+24"},
      {"D:202", "D:202"}, {"D:2026022x", "D:2026022x"},
      {"D:20260228134501+01'60'", "D:20260228134501+01'60'"},
      {"D:20260228134501Z01'00'", "D:20260228134501Z01'00'"}};
  for (const auto & d : dates) {
    Loaded l(document("/CreationDate (" + string(d.written) + ")", ""));
    EXPECT_EQ(text(info_of(l).values[GPDF_INFO_CREATED]), d.read) << d.written;
  }
}

TEST(Metadata, ReadsTheXmp) {
  Loaded l(document("",
      packet("<dc:title><rdf:Alt><rdf:li xml:lang=\"de\">Titel</rdf:li>"
             "<rdf:li xml:lang=\"x-default\">Title</rdf:li></rdf:Alt></dc:title>"
             "<dc:creator><rdf:Seq><rdf:li>One</rdf:li><rdf:li>Two</rdf:li>"
             "</rdf:Seq></dc:creator>"
             "<dc:description><rdf:Alt><rdf:li xml:lang=\"fr\">Sujet</rdf:li>"
             "</rdf:Alt></dc:description>"
             "<pdf:Keywords>k</pdf:Keywords>"
             "<xmp:CreateDate>2026-01-31T13:45:00.5+02:00</xmp:CreateDate>",
          " xmp:CreatorTool=\"Maker\" pdf:Producer=\"Writer\"")));
  const GPDF_Metadata m = xmp_of(l);
  EXPECT_EQ(text(m.values[GPDF_INFO_TITLE]), "Title");
  EXPECT_EQ(text(m.values[GPDF_INFO_AUTHOR]), "One, Two");
  EXPECT_EQ(text(m.values[GPDF_INFO_SUBJECT]), "Sujet");
  EXPECT_EQ(text(m.values[GPDF_INFO_KEYWORDS]), "k");
  EXPECT_EQ(text(m.values[GPDF_INFO_CREATOR]), "Maker");
  EXPECT_EQ(text(m.values[GPDF_INFO_PRODUCER]), "Writer");
  EXPECT_EQ(
      text(m.values[GPDF_INFO_CREATED]), "2026-01-31T13:45:00.5+02:00");
  EXPECT_EQ(m.values[GPDF_INFO_MODIFIED], nullptr);
}

TEST(Metadata, NothingThereIsNothingRead) {
  Loaded l(document("", ""));
  const GPDF_Metadata a = info_of(l);
  const GPDF_Metadata b = xmp_of(l);
  for (int f = 0; f < GPDF_INFO_FIELD_COUNT; f++) {
    EXPECT_EQ(a.values[f], nullptr) << f;
    EXPECT_EQ(b.values[f], nullptr) << f;
  }
}

TEST(Metadata, XmpThatIsNoXmlIsReported) {
  for (const string &bad : {string("<x:xmpmeta"),
           string("<!DOCTYPE x [<!ENTITY e SYSTEM \"file:///etc/hostname\">]>"
                  "<x>&e;</x>")}) {
    Loaded l(document("", bad));
    GPDF_Metadata m = {};
    EXPECT_EQ(gpdf_doc_xmp(l.doc, &m), GPDF_ERR_CORRUPT) << bad;
    EXPECT_TRUE(l.reported(GPDF_DIAG_XMP)) << bad;
  }
}

TEST(Metadata, DisagreementsAreReported) {
  Loaded l(document(
      "/Title (Same) /Author (Info) /Producer (P)"
      " /CreationDate (D:20260131134500+02'00') /ModDate (D:20260131134500Z)",
      packet("<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Same</rdf:li>"
             "</rdf:Alt></dc:title>"
             "<dc:creator><rdf:Seq><rdf:li>Xmp</rdf:li></rdf:Seq></dc:creator>"
             "<pdf:Keywords>only here</pdf:Keywords>"
             /* The same instant written another way, and another one. */
             "<xmp:CreateDate>2026-01-31T11:45:00Z</xmp:CreateDate>"
             "<xmp:ModifyDate>2026-01-31T13:46:00Z</xmp:ModifyDate>")));
  const GPDF_MetadataComparison c = compared(l);
  EXPECT_EQ(c.differ, bit(GPDF_INFO_AUTHOR) | bit(GPDF_INFO_MODIFIED));
  EXPECT_EQ(c.info_only, bit(GPDF_INFO_PRODUCER));
  EXPECT_EQ(c.xmp_only, bit(GPDF_INFO_KEYWORDS));
}

TEST(Metadata, DatesAgreeToTheLessPrecise) {
  const struct {
    const char * info;
    const char * xmp;
    bool same;
  } cases[] = {{"D:2026", "2026-05-01T00:00:00Z", true},
      {"D:20260501", "2026-05-02", false},
      {"D:202605011030Z", "2026-05-01T10:30:59Z", true},
      {"D:202605011030Z", "2026-05-01T10:31:00Z", false},
      {"D:2026050110Z", "2026-05-01T10:59Z", true},
      {"D:19691231235959Z", "1969-12-31T23:59Z", true},
      /* With no offset on one side, the fields are what is compared. */
      {"D:20260501103000", "2026-05-01T10:30:00+05:00", true},
      {"D:20260501103000", "2026-05-01T11:30:00", false}};
  for (const auto & c : cases) {
    Loaded l(document("/ModDate (" + string(c.info) + ")",
        packet("<xmp:ModifyDate>" + string(c.xmp) + "</xmp:ModifyDate>")));
    EXPECT_EQ(compared(l).differ, c.same ? 0 : bit(GPDF_INFO_MODIFIED))
        << c.info << " and " << c.xmp;
  }
}

GPDF_Metadata values(std::initializer_list<std::pair<GPDF_InfoField,
        const char *>> pairs) {
  GPDF_Metadata m = {};
  for (const auto & p : pairs) {
    m.values[p.first] = p.second;
  }
  return m;
}

const uint32_t ALL = (1u << GPDF_INFO_FIELD_COUNT) - 1;

const GPDF_Metadata EVERY = values({{GPDF_INFO_TITLE, "T <&> \xC3\xA9 \xF0\x9F\x98\x80"},
    {GPDF_INFO_AUTHOR, "A"}, {GPDF_INFO_SUBJECT, "S\nsecond"},
    {GPDF_INFO_KEYWORDS, "K"}, {GPDF_INFO_CREATOR, "C"},
    {GPDF_INFO_PRODUCER, "P"}, {GPDF_INFO_CREATED, "2026-01-31T13:45:00+02:00"},
    {GPDF_INFO_MODIFIED, "2026-02-01T00:00:00Z"},
    {GPDF_INFO_TRAPPED, "False"}});

/** Both records of a saved file hold what was set, and agree. */
void expect_every(const string & out) {
  Loaded back(out);
  ASSERT_EQ(back.result, GPDF_OK);
  const GPDF_Metadata a = info_of(back);
  const GPDF_Metadata b = xmp_of(back);
  for (int f = 0; f < GPDF_INFO_FIELD_COUNT; f++) {
    EXPECT_EQ(text(a.values[f]), EVERY.values[f]) << f;
    EXPECT_EQ(text(b.values[f]), EVERY.values[f]) << f;
  }
  const GPDF_MetadataComparison c = compared(back);
  EXPECT_EQ(c.differ | c.info_only | c.xmp_only, 0u);
}

TEST(Metadata, SettingWritesBothRecords) {
  for (const string & source : {document("", ""),
           document("/Title (Old) /Custom (kept)",
               packet("<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Old"
                      "</rdf:li></rdf:Alt></dc:title>",
                   " pdf:Producer=\"Old\"")),
           document("/Title (Old)", "this is not XML"),
           document("", "<a/>")}) {
    Loaded l(source);
    ASSERT_EQ(gpdf_doc_set_metadata(l.doc, &EVERY, ALL), GPDF_OK);
    expect_every(saved(l));
    expect_every(saved(l, GPDF_SAVE_APPEND));
  }
}

TEST(Metadata, ThePdfaClaimIsStated) {
  Loaded l(document("/Title (Kept)",
      packet("<dc:rights>mine</dc:rights>"
             "<pdfaid:part xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\">1"
             "</pdfaid:part>",
          "")));
  EXPECT_EQ(gpdf_doc_set_pdfa(nullptr, 2, 'B'), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfa(l.doc, 0, 'B'), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfa(l.doc, 4, 'B'), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfa(l.doc, 3, 0), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfa(l.doc, 5, 0), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfa(l.doc, 1, 'U'), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfa(l.doc, 2, 'C'), GPDF_ERR_INVALID);
  ASSERT_EQ(gpdf_doc_set_pdfa(l.doc, 2, 'U'), GPDF_OK);
  ASSERT_EQ(gpdf_doc_set_pdfa(l.doc, 3, 'A'), GPDF_OK);
  const string out = saved(l);
  EXPECT_TRUE(holds(out, ">3</pdfaid:part>"));
  EXPECT_TRUE(holds(out, ">A</pdfaid:conformance>"));
  EXPECT_FALSE(holds(out, ">1</pdfaid:part>"));
  EXPECT_FALSE(holds(out, ">2</pdfaid:part>"));
  EXPECT_FALSE(holds(out, ">U</pdfaid:conformance>"));
  EXPECT_TRUE(holds(out, "mine"));
  /* Part 4 states the year of its revision, and a level only if it is e or
   * f. */
  ASSERT_EQ(gpdf_doc_set_pdfa(l.doc, 4, 'E'), GPDF_OK);
  const string fourth = saved(l);
  EXPECT_TRUE(holds(fourth, ">4</pdfaid:part>"));
  EXPECT_TRUE(holds(fourth, ">2020</pdfaid:rev>"));
  EXPECT_TRUE(holds(fourth, ">E</pdfaid:conformance>"));
  ASSERT_EQ(gpdf_doc_set_pdfa(l.doc, 4, 0), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "pdfaid:conformance>"));
  ASSERT_EQ(gpdf_doc_set_pdfa(l.doc, 2, 'B'), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "pdfaid:rev>"));
  /* A document with no metadata is given some. */
  Loaded bare(document("", ""));
  ASSERT_EQ(gpdf_doc_set_pdfa(bare.doc, 1, 'B'), GPDF_OK);
  EXPECT_TRUE(holds(saved(bare), ">1</pdfaid:part>"));
}

TEST(Metadata, ThePdfuaClaimIsStated) {
  Loaded l(document("/Title (Kept)", packet("<dc:rights>mine</dc:rights>", "")));
  EXPECT_EQ(gpdf_doc_set_pdfua(nullptr, 1), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfua(l.doc, 3), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_pdfua(l.doc, 0), GPDF_ERR_INVALID);
  /* Part 2 states its revision, which part 1 has none of. */
  ASSERT_EQ(gpdf_doc_set_pdfua(l.doc, 2), GPDF_OK);
  const string two = saved(l);
  EXPECT_TRUE(holds(two, ">2</pdfuaid:part>"));
  EXPECT_TRUE(holds(two, ">2024</pdfuaid:rev>"));
  ASSERT_EQ(gpdf_doc_set_pdfua(l.doc, 1), GPDF_OK);
  EXPECT_FALSE(holds(saved(l), "pdfuaid:rev>"));
  ASSERT_EQ(gpdf_doc_set_pdfa(l.doc, 2, 'B'), GPDF_OK);
  ASSERT_EQ(gpdf_doc_set_pdfua(l.doc, 1), GPDF_OK);
  const string out = saved(l);
  EXPECT_TRUE(holds(out, ">1</pdfuaid:part>"));
  EXPECT_EQ(out.find(">1</pdfuaid:part>"), out.rfind(">1</pdfuaid:part>"));
  EXPECT_TRUE(holds(out, ">2</pdfaid:part>"));
  EXPECT_TRUE(holds(out, "mine"));
}

TEST(Metadata, APdfuaClaimBesidePdfaIsDescribed) {
  const string named = "http://www.aiim.org/pdfua/ns/id/</pdfaSchema:";
  /* In either order, once, and not beside part 4, which asks none. */
  for (int part = 1; part <= 4; part++) {
    for (bool first : {false, true}) {
      Loaded l(document("/Title (Kept)", packet("", "")));
      if (first) {
        ASSERT_EQ(gpdf_doc_set_pdfua(l.doc, 1), GPDF_OK);
      }
      ASSERT_EQ(gpdf_doc_set_pdfa(l.doc, part, part < 4 ? 'B' : 0), GPDF_OK);
      if (!first) {
        ASSERT_EQ(gpdf_doc_set_pdfua(l.doc, 1), GPDF_OK);
      }
      ASSERT_EQ(gpdf_doc_set_pdfua(l.doc, 1), GPDF_OK);
      const string out = saved(l);
      EXPECT_EQ(holds(out, named), part < 4) << part;
      EXPECT_EQ(out.find(named), out.rfind(named));
      EXPECT_EQ(holds(out, ">Integer</pdfaProperty:valueType>"), part < 4);
    }
  }
}

TEST(Metadata, WhatIsNotSetStays) {
  Loaded l(document("/Custom (kept) /Title (Old) /Author (Stays)",
      packet("<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">Old</rdf:li>"
             "</rdf:Alt></dc:title><dc:rights>mine</dc:rights>",
          " pdf:Producer=\"Stays\"")));
  const GPDF_Metadata m = values({{GPDF_INFO_TITLE, "New"}});
  ASSERT_EQ(gpdf_doc_set_metadata(l.doc, &m, bit(GPDF_INFO_TITLE)), GPDF_OK);
  EXPECT_EQ(text(info_of(l).values[GPDF_INFO_TITLE]), "New");
  EXPECT_EQ(text(info_of(l).values[GPDF_INFO_AUTHOR]), "Stays");
  EXPECT_EQ(text(xmp_of(l).values[GPDF_INFO_TITLE]), "New");
  EXPECT_EQ(text(xmp_of(l).values[GPDF_INFO_PRODUCER]), "Stays");
  const string out = saved(l);
  EXPECT_TRUE(holds(out, "(kept)"));
  EXPECT_TRUE(holds(out, "mine"));
  EXPECT_FALSE(holds(out, ">Old<"));
}

TEST(Metadata, NullRemovesAField) {
  Loaded l(document("/Title (Old) /Author (Stays)",
      packet("<dc:title>Old</dc:title>", " pdf:Producer=\"Gone\"")));
  const GPDF_Metadata none = {};
  ASSERT_EQ(gpdf_doc_set_metadata(l.doc, &none,
                bit(GPDF_INFO_TITLE) | bit(GPDF_INFO_PRODUCER)),
      GPDF_OK);
  EXPECT_EQ(info_of(l).values[GPDF_INFO_TITLE], nullptr);
  EXPECT_EQ(xmp_of(l).values[GPDF_INFO_TITLE], nullptr);
  EXPECT_EQ(xmp_of(l).values[GPDF_INFO_PRODUCER], nullptr);
  EXPECT_EQ(text(info_of(l).values[GPDF_INFO_AUTHOR]), "Stays");
}

TEST(Metadata, WhatGpdfGaveCanBeGivenBack) {
  Loaded l(document("/Title (Mine)", ""));
  const GPDF_Metadata m = info_of(l);
  ASSERT_EQ(gpdf_doc_set_metadata(l.doc, &m, ALL), GPDF_OK);
  EXPECT_EQ(text(xmp_of(l).values[GPDF_INFO_TITLE]), "Mine");
}

TEST(Metadata, RefusesWhatItCannotWrite) {
  const std::pair<GPDF_InfoField, const char *> bad[] = {
      {GPDF_INFO_TITLE, "\xC3"}, {GPDF_INFO_TITLE, "bell\a"},
      {GPDF_INFO_CREATED, "D:20260101"}, {GPDF_INFO_MODIFIED, "2026-02-30"},
      {GPDF_INFO_TRAPPED, "yes"}};
  for (const auto & b : bad) {
    Loaded l(document("/Title (Old)", ""));
    const GPDF_Metadata m = values({b});
    EXPECT_EQ(gpdf_doc_set_metadata(l.doc, &m, bit(b.first)), GPDF_ERR_INVALID)
        << b.second;
    EXPECT_FALSE(gpdf_doc_is_changed(l.doc)) << b.second;
  }
  Loaded l(document("", ""));
  const GPDF_Metadata m = {};
  EXPECT_EQ(gpdf_doc_set_metadata(l.doc, &m, 0), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_metadata(l.doc, &m, ALL + 1), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_metadata(l.doc, nullptr, ALL), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_set_metadata(nullptr, &m, ALL), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_info(l.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_info(nullptr, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_xmp(l.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_metadata_compare(l.doc, nullptr), GPDF_ERR_INVALID);
  EXPECT_EQ(gpdf_doc_viewer_preferences(l.doc, nullptr), GPDF_ERR_INVALID);
}

TEST(Metadata, RefusesEveryFormThatIsNoDate) {
  for (const char * bad : {"202", "2026-1", "2026-01-", "2026-01-1",
           "2026-01-01T", "2026-01-01T1", "2026-01-01T10", "2026-01-01T10:",
           "2026-01-01T10:00:", "2026-01-01T10:00:00.", "2026-01-01T10:00Z0",
           "2026-01-01T10:00+", "2026-01-01T10:00+01", "2026-01-01T10:00+01:x",
           "2026-01-01T10:00+x", "2026-01-01T10:00x"}) {
    Loaded l(document("", ""));
    const GPDF_Metadata m = values({{GPDF_INFO_CREATED, bad}});
    EXPECT_EQ(gpdf_doc_set_metadata(l.doc, &m, bit(GPDF_INFO_CREATED)),
        GPDF_ERR_INVALID)
        << bad;
  }
}

TEST(Metadata, XmpPastALimit) {
  string deep;
  for (int i = 0; i < 5000; i++) {
    deep += "<a>";
  }
  for (int i = 0; i < 5000; i++) {
    deep += "</a>";
  }
  Loaded l(document("", deep));
  GPDF_Metadata m = {};
  EXPECT_EQ(gpdf_doc_xmp(l.doc, &m), GPDF_ERR_LIMIT);
}

TEST(Metadata, EncryptedIsUnsupported) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R>>", PAGES, PAGE,
                    "<</Filter /Standard>>"},
      " /Encrypt 4 0 R"));
  GPDF_Metadata m = {};
  GPDF_ViewerPreferences v = {};
  EXPECT_EQ(gpdf_doc_info(l.doc, &m), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_xmp(l.doc, &m), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(gpdf_doc_set_metadata(l.doc, &m, 1), GPDF_ERR_UNSUPPORTED);
  EXPECT_EQ(
      gpdf_doc_viewer_preferences(l.doc, &v), GPDF_ERR_UNSUPPORTED);
}

TEST(Viewer, ReadsThePreferences) {
  Loaded l(file({"<</Type /Catalog /Pages 2 0 R /PageLayout /TwoColumnLeft"
                 " /PageMode /UseOutlines /ViewerPreferences 4 0 R>>",
      PAGES, PAGE,
      "<</HideToolbar true /HideMenubar true /HideWindowUI true"
      " /FitWindow true /CenterWindow false /DisplayDocTitle true"
      " /PickTrayByPDFSize true /NonFullScreenPageMode /UseNone"
      " /Direction /R2L /PrintScaling /None /Duplex /Simplex /NumCopies 3>>"}));
  GPDF_ViewerPreferences v = {};
  ASSERT_EQ(gpdf_doc_viewer_preferences(l.doc, &v), GPDF_OK);
  EXPECT_EQ(v.flags,
      GPDF_VIEW_HIDE_TOOLBAR | GPDF_VIEW_HIDE_MENUBAR |
          GPDF_VIEW_HIDE_WINDOW_UI | GPDF_VIEW_FIT_WINDOW |
          GPDF_VIEW_DISPLAY_TITLE | GPDF_VIEW_PICK_TRAY);
  EXPECT_EQ(text(v.page_layout), "TwoColumnLeft");
  EXPECT_EQ(text(v.page_mode), "UseOutlines");
  EXPECT_EQ(text(v.non_full_screen_mode), "UseNone");
  EXPECT_EQ(text(v.direction), "R2L");
  EXPECT_EQ(text(v.print_scaling), "None");
  EXPECT_EQ(text(v.duplex), "Simplex");
  EXPECT_EQ(v.copies, 3u);

  Loaded bare(document("", ""));
  ASSERT_EQ(gpdf_doc_viewer_preferences(bare.doc, &v), GPDF_OK);
  EXPECT_EQ(v.flags, 0u);
  EXPECT_EQ(v.page_layout, nullptr);
  EXPECT_EQ(v.copies, 0u);
}

/** Every property as "name form item|item", an item's language after '@'. */
string listed(Loaded & l) {
  static const char * const FORMS[] = {"text", "alt", "seq", "bag", "struct"};
  size_t count = 0;
  EXPECT_EQ(gpdf_doc_xmp_property_count(l.doc, &count), GPDF_OK);
  string out;
  for (size_t i = 0; i < count; i++) {
    GPDF_XmpProperty p = {};
    EXPECT_EQ(gpdf_doc_xmp_property(l.doc, i, &p), GPDF_OK);
    out += string(p.name) + " " + FORMS[p.form];
    for (size_t k = 0; k < p.item_count; k++) {
      out += string(k ? "|" : " ") + (p.items[k] ? p.items[k] : "?");
      if (p.languages[k]) {
        out += string("@") + p.languages[k];
      }
    }
    out += ";";
  }
  GPDF_XmpProperty p = {};
  EXPECT_EQ(gpdf_doc_xmp_property(l.doc, count, &p), GPDF_ERR_INVALID);
  return out;
}

const char * const PROPERTIES =
    "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">T</rdf:li>"
    "<rdf:li xml:lang=\"de\">U</rdf:li></rdf:Alt></dc:title>"
    "<dc:creator><rdf:Seq><rdf:li>A</rdf:li><rdf:li>B</rdf:li></rdf:Seq>"
    "</dc:creator>"
    "<dc:subject><rdf:Bag/></dc:subject>"
    "<xmp:BaseURL rdf:resource=\"http://example.invalid/\"/>"
    "<xmp:Thing rdf:parseType=\"Resource\"><xmp:Field>f</xmp:Field>"
    "</xmp:Thing>"
    "<xmp:Other xmp:Field=\"g\"/>"
    "<xmp:Held><rdf:Bag><rdf:li rdf:parseType=\"Resource\">"
    "<xmp:Field>h</xmp:Field></rdf:li></rdf:Bag></xmp:Held>"
    "<xmp:Empty></xmp:Empty>";

TEST(Metadata, ListsEveryProperty) {
  Loaded l(document("", packet(PROPERTIES,
                            " xmlns:pdfaid=\"http://www.aiim.org/pdfa/ns/id/\""
                            " pdfaid:part=\"2\"")));
  EXPECT_EQ(listed(l),
      "part text 2;title alt T@x-default|U@de;creator seq A|B;subject bag;"
      "BaseURL text http://example.invalid/;Thing struct;Other struct;"
      "Held bag ?;Empty text ;");
  GPDF_XmpProperty p = {};
  ASSERT_EQ(gpdf_doc_xmp_property(l.doc, 0, &p), GPDF_OK);
  EXPECT_STREQ(p.ns, "http://www.aiim.org/pdfa/ns/id/");

  Loaded none(document("", ""));
  EXPECT_EQ(listed(none), "");
  /* A change is seen. */
  GPDF_Metadata values = {};
  values.values[GPDF_INFO_PRODUCER] = "P";
  ASSERT_EQ(gpdf_doc_set_metadata(
                none.doc, &values, bit(GPDF_INFO_PRODUCER)),
      GPDF_OK);
  EXPECT_EQ(listed(none), "Producer text P;");
}

TEST(AllocationFailure, ListingEveryProperty) {
  const string source = document("", packet(PROPERTIES, " pdf:Keywords=\"k\""));
  for (size_t at = 0;; at++) {
    Failing failing;
    GPDF_Result r;
    {
      Loaded l(source, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = at;
      size_t n = 0;
      r = gpdf_doc_xmp_property_count(l.doc, &n);
      failing.left = SIZE_MAX;
      /* A failure is not remembered as a packet with nothing in it. */
      EXPECT_EQ(gpdf_doc_xmp_property_count(l.doc, &n), GPDF_OK) << at;
      EXPECT_EQ(n, 9u) << at;
    }
    EXPECT_EQ(failing.live, 0u) << at;
    if (!failing.failed) {
      EXPECT_EQ(r, GPDF_OK);
      break;
    }
    ASSERT_EQ(r, GPDF_ERR_OOM) << at;
  }
}

TEST(AllocationFailure, ReadingAndSettingMetadata) {
  const string source = document(
      "/Title <FEFF0041> /ModDate (D:2026) /Trapped /True",
      packet("<dc:creator><rdf:Seq><rdf:li>One</rdf:li><rdf:li>Two</rdf:li>"
             "</rdf:Seq></dc:creator>"
             "<dc:title><rdf:Alt><rdf:li>T</rdf:li></rdf:Alt></dc:title>",
          " pdf:Producer=\"P\""));
  for (size_t at = 0;; at++) {
    Failing failing;
    GPDF_Result r;
    {
      Loaded l(source, &failing.allocator);
      ASSERT_EQ(l.result, GPDF_OK);
      failing.left = at;
      GPDF_MetadataComparison c;
      GPDF_ViewerPreferences v;
      r = gpdf_doc_metadata_compare(l.doc, &c);
      if (r == GPDF_OK) {
        r = gpdf_doc_viewer_preferences(l.doc, &v);
      }
      if (r == GPDF_OK) {
        r = gpdf_doc_set_metadata(l.doc, &EVERY, ALL);
      }
      failing.left = SIZE_MAX;
    }
    EXPECT_EQ(failing.live, 0u) << at;
    if (!failing.failed) {
      EXPECT_EQ(r, GPDF_OK);
      break;
    }
    ASSERT_EQ(r, GPDF_ERR_OOM) << at;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
